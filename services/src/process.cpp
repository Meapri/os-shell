#include "os_services/process.hpp"

#include "os_services/paths.hpp"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/epoll.h>
#include <sys/pidfd.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <system_error>

extern char** environ;

namespace os_services {
namespace {

constexpr size_t kOutputMax = 16u << 20;
constexpr size_t kStreamErrorMax = 64u << 10; // a watcher may complain for as long as the session lasts
constexpr int kReadsPerTurn = 64;             // 1 MB, then the other sources have their turn
constexpr int kKillAfterMs = 2000;            // for what does not listen to SIGTERM
constexpr int kScopeTimeoutMs = 3000;

void closeFd(int& fd) {
    if (fd >= 0) close(fd);
    fd = -1;
}

int exitCodeOf(const siginfo_t& info) {
    return info.si_code == CLD_EXITED ? info.si_status : 128 + info.si_status;
}

// Whether execvp() would find something to run
bool isProgram(const std::string& name) {
    const auto runs = [](const std::string& path) {
        struct stat info{};
        return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode) && access(path.c_str(), X_OK) == 0;
    };
    if (name.empty()) return false;
    if (name.find('/') != name.npos) return runs(name);
    for (const std::string& dir : split(envOr("PATH", "/usr/local/bin:/usr/bin"), ':'))
        if (runs((dir.empty() ? "." : dir) + "/" + name)) return true;
    return false;
}

// Like the posix_spawn below, for a child that must not outlive this process: the kernel kills it when the thread
// that started it ends, also after a crash, which runs no destructor. posix_spawn has no such attribute.
// Between vfork() and exec the child borrows this process' memory: only system calls, and nothing that allocates.
int spawnTied(int& pidfd, char* const* args, char* const* envp, int out, int err, const char* cwd) {
    sigset_t all, before;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &before);
    const pid_t parent = getpid();
    volatile int failure = 0;
    const pid_t pid = vfork();
    if (pid == 0) {
        struct sigaction standard{};
        standard.sa_handler = SIG_DFL;
        for (int signal = 1; signal < NSIG; signal++) sigaction(signal, &standard, nullptr);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent) _exit(127); // died in between
        // Out of the way of 0, 1 and 2 first
        const int null = open("/dev/null", O_RDONLY | O_CLOEXEC);
        const int in = fcntl(null, F_DUPFD_CLOEXEC, 3), to = fcntl(out, F_DUPFD_CLOEXEC, 3),
                  errors = fcntl(err, F_DUPFD_CLOEXEC, 3);
        if (in >= 0 && to >= 0 && errors >= 0 && dup2(in, 0) == 0 && dup2(to, 1) == 1 && dup2(errors, 2) == 2
            && close_range(3, ~0u, 0) == 0 && (!cwd || chdir(cwd) == 0)) {
            sigset_t none;
            sigemptyset(&none);
            sigprocmask(SIG_SETMASK, &none, nullptr);
            execvpe(args[0], args, envp);
        }
        failure = errno;
        _exit(127);
    }
    int error = pid < 0 ? errno : failure;
    if (pid > 0) {
        if (!error && (pidfd = pidfd_open(pid, 0)) < 0) {
            error = errno;
            ::kill(pid, SIGKILL);
        }
        if (error)
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
    }
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
    return error;
}

} // namespace

bool LineBuffer::append(std::string_view data, const std::function<void(std::string_view)>& onLine) {
    while (true) {
        const size_t at = data.find('\n');
        if (at == data.npos) break;
        if (pending_.empty()) {
            onLine(data.substr(0, at));
        } else {
            std::string line = std::move(pending_);
            pending_.clear();
            line.append(data.substr(0, at));
            onLine(line);
        }
        data.remove_prefix(at + 1);
    }
    pending_.append(data);
    if (pending_.size() <= limit) return true;
    pending_.clear();
    return false;
}

struct ProcessRunner::Child {
    Id id = 0;
    int pidfd = -1;
    int out = -1;
    int err = -1;
    Reactor::Id watchPid = 0, watchOut = 0, watchErr = 0, timeout = 0;
    bool streaming = false;
    bool entering = false; // on its way into a scope, where its first output says that it has arrived
    LineBuffer lines;
    Line onLine;
    Done done;
    ProcessResult result;
};

ProcessRunner::~ProcessRunner() {
    while (!children_.empty()) {
        const auto child = children_.begin()->second;
        if (child->pidfd >= 0) {
            if (child->streaming) pidfd_send_signal(child->pidfd, SIGKILL, nullptr, 0);
            siginfo_t info{}; // the others only if they have ended already
            waitid(P_PIDFD, id_t(child->pidfd), &info, WEXITED | (child->streaming ? 0 : WNOHANG));
        }
        release(child);
    }
}

ProcessRunner::Id ProcessRunner::run(const std::vector<std::string>& argv, Done done, const ProcessOptions& options) {
    auto child = std::make_shared<Child>();
    child->done = std::move(done);
    return start(argv, options, std::move(child), false);
}

ProcessRunner::Id ProcessRunner::stream(const std::vector<std::string>& argv, Line onLine, Done onExit,
                                        const ProcessOptions& options) {
    auto child = std::make_shared<Child>();
    child->streaming = true;
    child->onLine = std::move(onLine);
    child->done = std::move(onExit);
    ProcessOptions endless = options;
    endless.timeoutMs = 0;
    return start(argv, endless, std::move(child), false);
}

bool ProcessRunner::detach(const std::vector<std::string>& argv, const ProcessOptions& options) {
    ProcessOptions endless = options;
    endless.timeoutMs = 0;
    const auto child = std::make_shared<Child>();
    start(argv, endless, child, true);
    return child->result.started;
}

// The scope is made by systemd-run, which then becomes the program. The line that `sh` writes in between tells a program
// that ended at once from a scope that could not be made.
bool ProcessRunner::detachScoped(const std::vector<std::string>& argv, const ProcessOptions& options) {
    if (argv.empty() || !isProgram(argv[0])) return false;
    std::vector<std::string> scoped{"systemd-run", "--user", "--scope", "--quiet", "--collect", "--expand-environment=no",
                                    "--slice=app-graphical.slice", "--description=" + argv[0], "--",
                                    // In a shell of its own: nobody may read it any more, and SIGPIPE must not end the program
                                    "/bin/sh", "-c", "(echo); exec \"$@\" >/dev/null 2>&1", "sh"};
    scoped.insert(scoped.end(), argv.begin(), argv.end());
    const auto child = std::make_shared<Child>();
    child->entering = true;
    child->done = [this, argv, options](const ProcessResult& result) {
        if (result.out.empty()) detach(argv, options); // no systemd, or none that answers
    };
    ProcessOptions limited = options;
    limited.timeoutMs = kScopeTimeoutMs;
    start(scoped, limited, child, false);
    return true;
}

ProcessRunner::Id ProcessRunner::start(const std::vector<std::string>& argv, const ProcessOptions& options,
                                       std::shared_ptr<Child> child, bool detached) {
    const Id id = child->id = ++last_;
    children_[id] = child;

    std::vector<std::string> envStorage;
    for (char** e = environ; *e; e++) {
        const std::string_view entry(*e);
        const std::string_view key = entry.substr(0, entry.find('=') + 1);
        if (std::none_of(options.env.begin(), options.env.end(),
                         [key](const std::string& o) { return std::string_view(o).starts_with(key); }))
            envStorage.emplace_back(entry);
    }
    envStorage.insert(envStorage.end(), options.env.begin(), options.env.end());
    std::vector<char*> envp, args;
    for (std::string& e : envStorage) envp.push_back(e.data());
    envp.push_back(nullptr);
    std::vector<std::string> argStorage = argv;
    for (std::string& a : argStorage) args.push_back(a.data());
    args.push_back(nullptr);

    int outPipe[2] = {-1, -1}, errPipe[2] = {-1, -1};
    int error = argv.empty() ? ENOENT : 0;
    if (!error && !detached && (pipe2(outPipe, O_CLOEXEC) < 0 || pipe2(errPipe, O_CLOEXEC) < 0)) error = errno;

    if (!error && child->streaming) {
        error = spawnTied(child->pidfd, args.data(), envp.data(), outPipe[1], errPipe[1],
                          options.cwd.empty() ? nullptr : options.cwd.c_str());
    } else if (!error) {
        posix_spawn_file_actions_t actions;
        posix_spawnattr_t attributes;
        posix_spawn_file_actions_init(&actions);
        posix_spawnattr_init(&attributes);
        posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
        if (detached) {
            posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
            posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
        } else {
            posix_spawn_file_actions_adddup2(&actions, outPipe[1], 1);
            posix_spawn_file_actions_adddup2(&actions, errPipe[1], 2);
        }
        // GPU and Wayland fds of the shell must not leak into applications
        posix_spawn_file_actions_addclosefrom_np(&actions, 3);
        if (!options.cwd.empty()) posix_spawn_file_actions_addchdir_np(&actions, options.cwd.c_str());
        sigset_t none, all;
        sigemptyset(&none);
        sigfillset(&all);
        posix_spawnattr_setsigmask(&attributes, &none);
        posix_spawnattr_setsigdefault(&attributes, &all);
        short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
        if (detached || child->entering) flags |= POSIX_SPAWN_SETSID;
        posix_spawnattr_setflags(&attributes, flags);
        error = pidfd_spawnp(&child->pidfd, args[0], &actions, &attributes, args.data(), envp.data());
        posix_spawnattr_destroy(&attributes);
        posix_spawn_file_actions_destroy(&actions);
    }
    closeFd(outPipe[1]);
    closeFd(errPipe[1]);

    if (error) {
        child->pidfd = -1;
        closeFd(outPipe[0]);
        closeFd(errPipe[0]);
        child->result.err = std::generic_category().message(error);
        reactor_.post([this, id] {
            const auto it = children_.find(id);
            if (it != children_.end()) finish(it->second);
        });
        return id;
    }

    child->result.started = true;
    child->watchPid = reactor_.watch(child->pidfd, EPOLLIN, [this, child](uint32_t) { finish(child); });
    if (!detached) {
        child->out = outPipe[0];
        child->err = errPipe[0];
        fcntl(child->out, F_SETFL, O_NONBLOCK);
        fcntl(child->err, F_SETFL, O_NONBLOCK);
        child->watchOut = reactor_.watch(child->out, EPOLLIN, [this, child](uint32_t) { readPipe(child, false, kReadsPerTurn); });
        child->watchErr = reactor_.watch(child->err, EPOLLIN, [this, child](uint32_t) { readPipe(child, true, kReadsPerTurn); });
    }
    if (options.timeoutMs > 0) {
        child->timeout = reactor_.after(options.timeoutMs, [child] {
            child->timeout = 0;
            child->result.timedOut = true;
            pidfd_send_signal(child->pidfd, SIGKILL, nullptr, 0);
        });
    }
    return id;
}

// What is left after `turns` reads is reported again by the loop
void ProcessRunner::readPipe(const std::shared_ptr<Child>& child, bool isError, int turns) {
    int& fd = isError ? child->err : child->out;
    char buffer[16384];
    while (fd >= 0 && turns-- > 0) {
        const ssize_t n = read(fd, buffer, sizeof buffer);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) return;
        if (n <= 0) {
            reactor_.unwatch(isError ? child->watchErr : child->watchOut);
            closeFd(fd);
            return;
        }
        const std::string_view data(buffer, size_t(n));
        if (child->streaming && !isError) {
            // onLine may kill the process, which closes the fd
            child->lines.append(data, [&](std::string_view line) {
                if (const Line onLine = child->onLine) onLine(line);
            });
        } else {
            std::string& sink = isError ? child->result.err : child->result.out;
            const size_t most = child->streaming ? kStreamErrorMax : kOutputMax;
            if (sink.size() < most) sink.append(data.substr(0, most - sink.size()));
        }
        if (child->entering && !isError) {
            // In its scope, and about to become the program: from here on like any other that was detached
            child->entering = false;
            reactor_.cancel(child->timeout);
            child->timeout = 0;
            reactor_.unwatch(child->watchOut);
            reactor_.unwatch(child->watchErr);
            closeFd(child->out);
            closeFd(child->err);
        }
    }
}

void ProcessRunner::finish(const std::shared_ptr<Child>& child) {
    if (child->pidfd >= 0) {
        siginfo_t info{};
        if (waitid(P_PIDFD, id_t(child->pidfd), &info, WEXITED | WNOHANG) < 0 || info.si_pid == 0) return;
        child->result.exitCode = exitCodeOf(info);
        // What is still in the pipes. A background grandchild may keep them open, so no waiting for EOF.
        // A pipe holds 64 KB, or 1 MB at most; what such a grandchild goes on writing is not ours.
        readPipe(child, false, kReadsPerTurn * 2);
        readPipe(child, true, kReadsPerTurn * 2);
    }
    const Done done = std::move(child->done);
    const auto keep = child;
    release(child);
    if (done) done(keep->result);
}

void ProcessRunner::release(const std::shared_ptr<Child>& child) {
    const auto keep = child;
    reactor_.unwatch(keep->watchPid);
    reactor_.unwatch(keep->watchOut);
    reactor_.unwatch(keep->watchErr);
    reactor_.cancel(keep->timeout);
    closeFd(keep->pidfd);
    closeFd(keep->out);
    closeFd(keep->err);
    keep->onLine = {};
    keep->done = {};
    children_.erase(keep->id);
}

void ProcessRunner::kill(Id id) {
    const auto it = children_.find(id);
    if (it == children_.end()) return;
    const auto child = it->second;
    child->onLine = {};
    child->done = {};
    if (child->pidfd < 0) return;
    pidfd_send_signal(child->pidfd, SIGTERM, nullptr, 0); // finish() reaps it
    reactor_.cancel(child->timeout);
    child->timeout = reactor_.after(kKillAfterMs, [child] {
        child->timeout = 0;
        pidfd_send_signal(child->pidfd, SIGKILL, nullptr, 0);
    });
}

} // namespace os_services
