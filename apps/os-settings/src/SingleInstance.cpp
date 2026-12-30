#include "SingleInstance.h"
#include "os_services/paths.hpp"
#include <fcntl.h>
#include <poll.h>
#include <sys/epoll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstring>

namespace {
constexpr size_t kLineMax = 256;

std::optional<sockaddr_un> addressOf(const std::string &path) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof(address.sun_path)) return {};
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    return address;
}
} // namespace

std::optional<InstanceCommand> InstanceCommand::parse(std::string_view line) {
    line = os_services::trim(line);
    if (line == "quit") return InstanceCommand{Kind::Quit, {}};
    if (line == "ping") return InstanceCommand{Kind::Ping, {}};
    if (line == "show") return InstanceCommand{Kind::Show, {}};
    if (line.starts_with("show ")) {
        if (const auto section = parseSection(os_services::trim(line.substr(5)))) return InstanceCommand{Kind::Show, section};
    }
    return {};
}

std::string InstanceCommand::line() const {
    switch (kind) {
        case Kind::Quit: return "quit";
        case Kind::Ping: return "ping";
        case Kind::Show: break;
    }
    return section ? std::string("show ") + infoOf(*section).id : "show";
}

SingleInstance::SingleInstance(std::string path) : path_(std::move(path)) {
    if (path_.empty()) path_ = os_services::paths::runtimeDir() + "/os-settings.sock";
}

SingleInstance::~SingleInstance() {
    while (!clients_.empty()) drop(clients_.begin()->first);
    if (listener_ >= 0) {
        unlink(path_.c_str());
        close(listener_);
    }
}

std::optional<std::string> SingleInstance::send(const std::string &path, std::string_view line, int timeoutMs) {
    const auto address = addressOf(path);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (!address || fd < 0 || connect(fd, reinterpret_cast<const sockaddr *>(&*address), sizeof(*address)) < 0) {
        if (fd >= 0) close(fd);
        return {};
    }
    const std::string message = std::string(line) + "\n";
    std::string reply;
    if (::send(fd, message.data(), message.size(), MSG_NOSIGNAL) == ssize_t(message.size())) {
        char buffer[256];
        pollfd ready{fd, POLLIN, 0};
        while (reply.find('\n') == reply.npos && poll(&ready, 1, timeoutMs) > 0) {
            const ssize_t size = ::read(fd, buffer, sizeof(buffer));
            if (size <= 0) break;
            reply.append(buffer, size_t(size));
        }
    }
    close(fd);
    return std::string(os_services::trim(reply)); // empty when it hangs
}

SingleInstance::Result SingleInstance::acquire(const InstanceCommand &command) {
    // The lock closes the gap between finding nobody and listening, for two launches at once. The kernel
    // drops it with the descriptor, so a crash leaves nothing behind that matters.
    const int lock = open((path_ + ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (lock < 0) return Result::Failed;
    Result result = Result::Failed;
    if (flock(lock, LOCK_EX) == 0) {
        if (const auto reply = send(path_, command.line())) {
            result = reply->starts_with("ok") ? Result::Delivered : Result::Failed;
        } else if (listen()) {
            result = Result::Primary;
        }
    }
    close(lock);
    return result;
}

bool SingleInstance::listen() {
    const auto address = addressOf(path_);
    if (!address) return false;
    unlink(path_.c_str()); // left by a crash: nobody answered
    listener_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listener_ < 0) return false;
    if (bind(listener_, reinterpret_cast<const sockaddr *>(&*address), sizeof(*address)) < 0 || ::listen(listener_, 8) < 0) {
        close(listener_);
        listener_ = -1;
        return false;
    }
    reactor_.watch(listener_, EPOLLIN, [this](uint32_t) { accept(); });
    return true;
}

void SingleInstance::accept() {
    const int fd = accept4(listener_, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (fd < 0) return;
    clients_[fd].watch = reactor_.watch(fd, EPOLLIN, [this, fd](uint32_t) { read(fd); });
}

void SingleInstance::read(int fd) {
    std::string &input = clients_[fd].input;
    char buffer[kLineMax];
    const ssize_t size = ::read(fd, buffer, sizeof(buffer));
    if (size < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (size > 0) input.append(buffer, size_t(size));
    const size_t end = input.find('\n');
    if (end == input.npos && size > 0 && input.size() <= kLineMax) return;
    const auto command = end == input.npos ? std::nullopt : InstanceCommand::parse(std::string_view(input).substr(0, end));
    const std::string reply = !command                                    ? "error unknown command\n"
                              : command->kind == InstanceCommand::Kind::Ping ? "ok " + std::to_string(getpid()) + "\n"
                                                                             : "ok\n";
    [[maybe_unused]] const ssize_t sent = ::send(fd, reply.data(), reply.size(), MSG_NOSIGNAL);
    drop(fd);
    if (command && command->kind != InstanceCommand::Kind::Ping && onCommand) onCommand(*command);
}

void SingleInstance::drop(int fd) {
    reactor_.unwatch(clients_[fd].watch);
    clients_.erase(fd);
    close(fd);
}
