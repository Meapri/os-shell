#include "ime_watch.hpp"

#include "os_services/json.hpp"

#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace os_lock {

ImeWatch::~ImeWatch() { close(); }

std::string ImeWatch::defaultSocket() {
    const char *directory = std::getenv("XDG_RUNTIME_DIR");
    return directory && *directory ? std::string(directory) + "/hanul-ime.sock" : std::string();
}

void ImeWatch::start(const std::string &socketPath) {
    close();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (socketPath.empty() || socketPath.size() >= sizeof(address.sun_path)) return;
    std::memcpy(address.sun_path, socketPath.c_str(), socketPath.size());
    fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd_ < 0) return;
    constexpr std::string_view kWatch = "watch\n";
    if (connect(fd_, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 ||
        send(fd_, kWatch.data(), kWatch.size(), MSG_NOSIGNAL) != ssize_t(kWatch.size())) {
        return close();
    }
    watch_ = loop_.watch(fd_, EPOLLIN, [this](uint32_t) { read(); });
}

void ImeWatch::read() {
    char buffer[1024];
    ssize_t size = 0;
    while ((size = recv(fd_, buffer, sizeof(buffer), 0)) > 0) {
        line_.append(buffer, size_t(size));
        for (size_t end = 0; (end = line_.find('\n')) != line_.npos; line_.erase(0, end + 1)) {
            const auto json = os_services::Json::parse(std::string_view(line_).substr(0, end));
            const std::string mode = json ? (*json)["mode"].string() : std::string();
            if (mode == "hangul") setMode(Mode::Hangul);
            else if (mode == "en") setMode(Mode::Latin);
        }
        if (line_.size() > 65536) size = 0; // not hanul-ime
        if (size == 0) break;
    }
    if (size == 0 || (size < 0 && errno != EAGAIN && errno != EINTR)) {
        close();
        setMode(Mode::None);
    }
}

void ImeWatch::close() {
    watch_.reset();
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
    line_.clear();
}

void ImeWatch::setMode(Mode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    changed.emit();
}

} // namespace os_lock
