#include "os_shell/core/ipc_server.hpp"

#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>

namespace os_shell::core {
namespace {

constexpr int kBacklog = 32;
// A client that connects and then says nothing is dropped once this many newer ones came.
constexpr size_t kMaxClients = 32;

std::vector<std::string> split(std::string_view line) {
    std::vector<std::string> words;
    words.reserve(4);
    while (true) {
        const size_t begin = line.find_first_not_of(" \t\r");
        if (begin == line.npos) return words;
        const size_t end = std::min(line.find_first_of(" \t\r", begin), line.size());
        words.emplace_back(line.substr(begin, end - begin));
        line.remove_prefix(end);
    }
}

bool makeAddress(const std::string &path, sockaddr_un &address) {
    address = {};
    address.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof(address.sun_path)) return false;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    return true;
}

bool answers(const sockaddr_un &address) {
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    // EAGAIN: alive, with a full backlog
    const bool alive = connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0 || errno == EAGAIN;
    close(fd);
    return alive;
}

} // namespace

IpcServer::Client::~Client() {
    watch.reset();
    if (fd >= 0) close(fd);
}

IpcServer::IpcServer(uiui::wayland::EventLoop &loop, Handler handler) : loop_(loop), handler_(std::move(handler)) {}

IpcServer::~IpcServer() {
    stop();
}

bool IpcServer::start(std::string path, std::string *error) {
    stop();
    if (path.empty()) path = ipcSocketPath();
    const auto fail = [&](std::string reason) {
        if (error) *error = std::move(reason);
        return false;
    };
    sockaddr_un address;
    if (!makeAddress(path, address)) return fail("no usable socket path: \"" + path + "\"");

    struct stat info{};
    if (lstat(path.c_str(), &info) == 0) {
        if (!S_ISSOCK(info.st_mode)) return fail(path + " exists and is not a socket");
        if (answers(address)) return fail("another shell already listens at " + path);
        unlink(path.c_str());
    }
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return fail(std::string("socket: ") + std::strerror(errno));
    // Before bind, which creates the file with the descriptor's mode: never open to other users
    fchmod(fd, S_IRUSR | S_IWUSR);
    if (bind(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0 || listen(fd, kBacklog) != 0) {
        const std::string reason = std::strerror(errno);
        close(fd);
        return fail(path + ": " + reason);
    }
    if (stat(path.c_str(), &info) == 0) inode_ = info.st_ino;
    listener_ = fd;
    spare_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
    path_ = std::move(path);
    watch_ = loop_.watch(fd, EPOLLIN, [this](uint32_t) { accept(); });
    return true;
}

void IpcServer::stop() {
    clients_.clear();
    watch_.reset();
    if (listener_ < 0) return;
    close(listener_);
    listener_ = -1;
    if (spare_ >= 0) close(std::exchange(spare_, -1));
    // Only our own: a newer shell may have replaced it
    struct stat info{};
    if (lstat(path_.c_str(), &info) == 0 && info.st_ino == inode_) unlink(path_.c_str());
}

void IpcServer::accept() {
    while (listener_ >= 0) {
        const int fd = accept4(listener_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            // Without a descriptor left the client stays in the queue, and the loop would be told about it without end.
            // The one in reserve takes it in, to turn it away.
            if ((errno == EMFILE || errno == ENFILE) && spare_ >= 0) {
                close(std::exchange(spare_, -1));
                const int refused = accept4(listener_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
                const bool took = refused >= 0;
                if (took) close(refused);
                spare_ = open("/dev/null", O_RDONLY | O_CLOEXEC);
                if (took) continue;
            }
            return;
        }
        // Fast path: os-shell-ctl sends the whole request before we even accept, so try a single
        // non-blocking recv before allocating a Client or touching epoll.
        char buffer[1024];
        ssize_t size = 0;
        do {
            size = recv(fd, buffer, sizeof(buffer), 0);
        } while (size < 0 && errno == EINTR);

        if (size > 0) {
            const std::string_view chunk(buffer, size_t(size));
            const size_t end = chunk.find('\n');
            if (end != std::string_view::npos) {
                const std::string response = respond(chunk.substr(0, end));
                [[maybe_unused]] const ssize_t sent =
                    send(fd, response.data(), response.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
                close(fd);
                continue;
            }
        } else if (size == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
            close(fd);
            continue;
        }

        if (clients_.size() >= kMaxClients) clients_.pop_front();
        Client &client = *clients_.emplace_back(std::make_unique<Client>());
        client.fd = fd;
        if (size > 0) client.received.assign(buffer, size_t(size));
        client.watch = loop_.watch(fd, EPOLLIN | EPOLLRDHUP, [this, &client](uint32_t ready) { read(client, ready); });
        // Drain any remaining bytes already queued (e.g. >1024 B or EOF right behind the first chunk)
        if (size > 0) read(client, 0);
    }
}

void IpcServer::drop(const Client &client) {
    std::erase_if(clients_, [&](const auto &entry) { return entry.get() == &client; });
}

void IpcServer::read(Client &client, uint32_t ready) {
    char buffer[1024];
    bool ended = (ready & (EPOLLHUP | EPOLLERR)) != 0;
    while (true) {
        const ssize_t size = recv(client.fd, buffer, sizeof(buffer), 0);
        if (size > 0) {
            client.received.append(buffer, size_t(size));
            if (client.received.size() > kMaxIpcRequest || client.received.find('\n') != std::string::npos) break;
            continue;
        }
        if (size < 0 && errno == EINTR) continue;
        ended = ended || size == 0 || (errno != EAGAIN && errno != EWOULDBLOCK);
        break;
    }
    const size_t end = client.received.find('\n');
    const bool complete = end != std::string::npos;
    const bool tooLong = !complete && client.received.size() > kMaxIpcRequest;
    if (!complete && !tooLong && !ended) return;

    // The handler may stop this server, so detach fd and drop the client before running it.
    const int fd = std::exchange(client.fd, -1);
    std::string line = std::move(client.received);
    if (complete) line.resize(end);
    drop(client);
    if (fd < 0) return;
    if (!line.empty() || complete) {
        const std::string response = tooLong ? "error the request is too long\n" : respond(line);
        // Far smaller than a socket buffer, so this neither blocks nor stops half way.
        [[maybe_unused]] const ssize_t sent = send(fd, response.data(), response.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
    }
    close(fd);
}

std::string IpcServer::respond(std::string_view line) {
    const auto words = split(line);
    IpcReply reply;
    if (words.empty()) {
        reply = IpcReply::failure("empty request");
    } else if (const auto *command = findIpcCommand(words[0]); !command) {
        reply = IpcReply::failure("unknown command: " + words[0]);
    } else if (const int count = int(words.size()) - 1; count < command->minArgs || count > command->maxArgs) {
        reply = IpcReply::failure(
            "usage: " + words[0] + (command->usage.empty() ? "" : " " + std::string(command->usage))
        );
    } else {
        reply = handler_ ? handler_(words) : IpcReply::failure("no handler");
    }
    const std::string_view prefix = reply.ok ? "ok" : "error";
    std::string text;
    text.reserve(prefix.size() + (reply.text.empty() ? 0 : 1 + reply.text.size()) + 1);
    text.append(prefix);
    if (!reply.text.empty()) {
        text.push_back(' ');
        text.append(reply.text);
        std::replace(text.begin() + long(prefix.size() + 1), text.end(), '\n', ' ');
    }
    text.push_back('\n');
    return text;
}

} // namespace os_shell::core
