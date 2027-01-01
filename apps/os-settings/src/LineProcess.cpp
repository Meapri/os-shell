#include "LineProcess.h"
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/epoll.h>
#include <sys/pidfd.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstring>

namespace {
constexpr size_t kLongestLine = 1 << 20, kLongestError = 2048;

void closeFd(int &fd) {
    if (fd >= 0) ::close(fd);
    fd = -1;
}
} // namespace

LineProcess::LineProcess(uiui::wayland::EventLoop &loop, const std::vector<std::string> &argv, Line onLine, Exit onExit)
    : loop_(loop), onLine_(std::move(onLine)), onExit_(std::move(onExit)) {
    int out[2] = {-1, -1}, err[2] = {-1, -1};
    int error = pipe2(out, O_CLOEXEC) < 0 || pipe2(err, O_CLOEXEC) < 0 ? errno : 0;
    if (!error) {
        auto storage = argv;
        std::vector<char *> arguments;
        for (auto &argument : storage) arguments.push_back(argument.data());
        arguments.push_back(nullptr);
        posix_spawn_file_actions_t actions;
        posix_spawnattr_t attributes;
        posix_spawn_file_actions_init(&actions);
        posix_spawnattr_init(&attributes);
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
        posix_spawn_file_actions_adddup2(&actions, err[1], STDERR_FILENO);
        posix_spawn_file_actions_addclosefrom_np(&actions, STDERR_FILENO + 1);
        sigset_t none, all;
        sigemptyset(&none);
        sigfillset(&all);
        posix_spawnattr_setsigmask(&attributes, &none);
        posix_spawnattr_setsigdefault(&attributes, &all);
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
        error = pidfd_spawnp(&pidfd_, arguments[0], &actions, &attributes, arguments.data(), environ);
        posix_spawnattr_destroy(&attributes);
        posix_spawn_file_actions_destroy(&actions);
    }
    closeFd(out[1]);
    closeFd(err[1]);
    out_ = out[0];
    err_ = err[0];
    if (error) {
        pidfd_ = -1;
        closeFd(out_);
        closeFd(err_);
        loop_.post([this, alive = alive_, text = std::string(std::strerror(error))] {
            if (*alive && onExit_) onExit_(127, text);
        });
        return;
    }
    fcntl(out_, F_SETFL, O_NONBLOCK);
    fcntl(err_, F_SETFL, O_NONBLOCK);
    outWatch_ = loop_.watch(out_, EPOLLIN, [this](uint32_t) { read(); });
    errWatch_ = loop_.watch(err_, EPOLLIN, [this](uint32_t) { readErrors(); });
    exitWatch_ = loop_.watch(pidfd_, EPOLLIN, [this](uint32_t) { reap(); });
}

LineProcess::~LineProcess() {
    hangUp();
    *alive_ = false;
    exitWatch_.reset();
    if (pidfd_ >= 0) {
        siginfo_t info{};
        waitid(P_PIDFD, id_t(pidfd_), &info, WEXITED | WNOHANG);
    }
    closeFd(pidfd_);
}

void LineProcess::hangUp() {
    onLine_ = {};
    onExit_ = {};
    outWatch_.reset();
    errWatch_.reset();
    closeFd(out_);
    closeFd(err_);
    // While pkexec still asks for the password it runs as this user, and only a signal ends it
    if (pidfd_ >= 0) pidfd_send_signal(pidfd_, SIGTERM, nullptr, 0);
}

void LineProcess::read() {
    char buffer[16384];
    const auto alive = alive_;
    while (out_ >= 0) {
        const ssize_t size = ::read(out_, buffer, sizeof(buffer));
        if (size < 0 && errno == EINTR) continue;
        if (size < 0 && errno == EAGAIN) return;
        if (size <= 0) {
            outWatch_.reset();
            closeFd(out_);
            return;
        }
        pending_.append(buffer, size_t(size));
        size_t start = 0;
        for (size_t end; (end = pending_.find('\n', start)) != std::string::npos; start = end + 1) {
            // A copy, since the line may be what makes its reader hang up
            if (const auto onLine = onLine_; onLine && end > start)
                onLine(std::string_view(pending_).substr(start, end - start));
            if (!*alive) return;
        }
        pending_.erase(0, start);
        if (pending_.size() > kLongestLine) pending_.clear();
    }
}

// Read all the time, or a program that complains a lot would wait for room in the pipe. Only the beginning is kept.
void LineProcess::readErrors() {
    char buffer[2048];
    while (err_ >= 0) {
        const ssize_t size = ::read(err_, buffer, sizeof(buffer));
        if (size < 0 && errno == EINTR) continue;
        if (size < 0 && errno == EAGAIN) return;
        if (size <= 0) {
            errWatch_.reset();
            closeFd(err_);
            return;
        }
        errors_.append(buffer, std::min(size_t(size), kLongestError - std::min(errors_.size(), kLongestError)));
    }
}

void LineProcess::reap() {
    siginfo_t info{};
    if (waitid(P_PIDFD, id_t(pidfd_), &info, WEXITED | WNOHANG) < 0 || info.si_pid == 0) return;
    const auto alive = alive_;
    read(); // what is still in the pipe
    if (!*alive) return;
    readErrors();
    const auto errors = std::move(errors_);
    outWatch_.reset();
    errWatch_.reset();
    closeFd(out_);
    closeFd(err_);
    closeFd(pidfd_);
    const auto onExit = std::move(onExit_);
    const auto watch = std::move(exitWatch_); // ends after this function
    if (onExit) onExit(info.si_code == CLD_EXITED ? info.si_status : 128 + info.si_status, errors);
}
