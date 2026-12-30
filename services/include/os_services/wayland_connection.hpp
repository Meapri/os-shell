// A service's own Wayland connection, driven by its Reactor. Never blocks after connecting.
#pragma once

#include "os_services/reactor.hpp"

#include <wayland-client-core.h>

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

struct wl_registry;
struct wl_callback;

namespace os_services {

class WaylandConnection {
public:
    struct Global {
        uint32_t name;
        std::string interface;
        uint32_t version;
    };
    std::function<void(const Global&)> onGlobal;
    std::function<void(uint32_t name)> onGlobalRemoved;
    std::function<void()> onDisconnected; // the compositor went away or raised a protocol error

    explicit WaylandConnection(Reactor& reactor) : reactor_(reactor) {}
    ~WaylandConnection() { disconnect(); }
    WaylandConnection(const WaylandConnection&) = delete;
    WaylandConnection& operator=(const WaylandConnection&) = delete;

    // An empty name means $WAYLAND_DISPLAY
    bool connect(const std::string& display = {});
    // Not from inside a Wayland event handler
    void disconnect();
    explicit operator bool() const { return display_ != nullptr; }

    // Runs once the compositor has handled everything sent so far
    void sync(std::function<void()> done);
    void* bind(const Global& global, const wl_interface* interface, uint32_t maxVersion);
    // Call after sending requests from outside an event handler
    void flush();

private:
    struct Sync;
    void read();
    void lost();

    Reactor& reactor_;
    wl_display* display_ = nullptr;
    wl_registry* registry_ = nullptr;
    Reactor::Id watch_ = 0;
    std::vector<Sync*> syncs_;
    bool reading_ = false;
};

} // namespace os_services
