#include "os_services/unix_socket.hpp"

#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace os_services {

bool UnixSocket::connect(const std::string& path) {
    close();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof address.sun_path) return false;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    // A Unix connect() finishes at once. EAGAIN means a full backlog; the caller retries later.
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) < 0) {
        ::close(fd);
        return false;
    }
    fd_ = fd;
    watch_ = reactor_.watch(fd_, EPOLLIN, [this](uint32_t events) { ready(events); });
    return true;
}

void UnixSocket::close() {
    if (fd_ < 0) return;
    *alive_ = false; // stops a ready() that is still on the stack
    alive_ = std::make_shared<bool>(true);
    reactor_.unwatch(watch_);
    ::close(fd_);
    fd_ = -1;
    outgoing_.clear();
}

void UnixSocket::send(std::string_view data) {
    if (fd_ < 0) return;
    outgoing_.append(data);
    if (!flush()) {
        // Reported from the loop, so callers never see onClosed from inside send()
        reactor_.modify(watch_, EPOLLIN | EPOLLOUT);
    }
}

bool UnixSocket::flush() {
    size_t sent = 0;
    bool ok = true;
    while (sent < outgoing_.size()) {
        const ssize_t n = ::send(fd_, outgoing_.data() + sent, outgoing_.size() - sent, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            ok = errno == EAGAIN;
            break;
        }
        sent += size_t(n);
    }
    outgoing_.erase(0, sent);
    if (ok) reactor_.modify(watch_, outgoing_.empty() ? EPOLLIN : EPOLLIN | EPOLLOUT);
    return ok;
}

void UnixSocket::fail() {
    close();
    if (const auto callback = onClosed) callback();
}

void UnixSocket::ready(uint32_t events) {
    const auto alive = alive_;
    if (events & EPOLLIN) {
        char buffer[65536];
        // Bounded, so one busy socket cannot starve the others. epoll reports the rest again.
        for (int i = 0; i < 16; i++) {
            const ssize_t n = recv(fd_, buffer, sizeof buffer, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && errno == EAGAIN) break;
            if (n <= 0) {
                fail();
                return;
            }
            if (onData) onData({buffer, size_t(n)});
            if (!*alive) return;
        }
    } else if (events & (EPOLLHUP | EPOLLERR)) {
        fail();
        return;
    }
    if (events & EPOLLOUT && !flush()) fail();
}

} // namespace os_services
