// Non-blocking client for the Unix sockets of Hyprland and os-agentd.
#pragma once

#include "os_services/process.hpp"
#include "os_services/reactor.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace os_services {

class UnixSocket {
public:
    std::function<void(std::string_view data)> onData;
    // The peer closed the connection, or it broke. The socket is closed by then.
    std::function<void()> onClosed;

    explicit UnixSocket(Reactor& reactor) : reactor_(reactor) {}
    ~UnixSocket() { close(); }
    UnixSocket(const UnixSocket&) = delete;
    UnixSocket& operator=(const UnixSocket&) = delete;

    bool connect(const std::string& path);
    bool connected() const { return fd_ >= 0; }
    void send(std::string_view data);
    void close();

private:
    void ready(uint32_t events);
    bool flush();
    void fail();

    Reactor& reactor_;
    int fd_ = -1;
    Reactor::Id watch_ = 0;
    std::string outgoing_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

} // namespace os_services
