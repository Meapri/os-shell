#include "os_services/process.hpp"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/epoll.h>
#include <sys/pidfd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <system_error>

extern char** environ;

namespace os_services {
namespace {

constexpr size_t kOutputMax = 16u << 20;

void closeFd(int& fd) {
    if (fd >= 0) close(fd);
    fd = -1;
}

int exitCodeOf(const siginfo_t& info) {
    return info.si_code == CLD_EXITED ? info.si_status : 128 + info.si_status;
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
    LineBuffer lines;
    Line onLine;
    Done done;
    ProcessResult result;
};

ProcessRunner::~ProcessRunner() {
    while (!children_.empty()) {
        const auto child = children_.begin()->second;
        if (child->streaming) {
            pidfd_send_signal(child->pidfd, SIGKILL, nullptr, 0);
            siginfo_t info{};
            waitid(P_PIDFD, id_t(child->pidfd), &info, WEXITED);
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

    if (!error) {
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
        if (detached) flags |= POSIX_SPAWN_SETSID;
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
        child->watchOut = reactor_.watch(child->out, EPOLLIN, [this, child](uint32_t) { readPipe(child, false); });
        child->watchErr = reactor_.watch(child->err, EPOLLIN, [this, child](uint32_t) { readPipe(child, true); });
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

void ProcessRunner::readPipe(const std::shared_ptr<Child>& child, bool isError) {
    int& fd = isError ? child->err : child->out;
    char buffer[16384];
    while (fd >= 0) {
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
            if (sink.size() < kOutputMax) sink.append(data);
        }
    }
}

void ProcessRunner::finish(const std::shared_ptr<Child>& child) {
    if (child->pidfd >= 0) {
        siginfo_t info{};
        if (waitid(P_PIDFD, id_t(child->pidfd), &info, WEXITED | WNOHANG) < 0 || info.si_pid == 0) return;
        child->result.exitCode = exitCodeOf(info);
        // What is still in the pipes. A background grandchild may keep them open, so no waiting for EOF.
        readPipe(child, false);
        readPipe(child, true);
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
    if (child->pidfd >= 0) pidfd_send_signal(child->pidfd, SIGTERM, nullptr, 0); // finish() reaps it
}

} // namespace os_services
