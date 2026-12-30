#include "os_services/wayland_connection.hpp"

#include <sys/epoll.h>
#include <wayland-client.h>

#include <algorithm>
#include <cerrno>

namespace os_services {

struct WaylandConnection::Sync {
    WaylandConnection* self;
    wl_callback* callback;
    std::function<void()> done;
};

bool WaylandConnection::connect(const std::string& display) {
    disconnect();
    display_ = wl_display_connect(display.empty() ? nullptr : display.c_str());
    if (!display_) return false;
    static constexpr wl_registry_listener kListener{
        [](void* data, wl_registry*, uint32_t name, const char* interface, uint32_t version) {
            auto* self = static_cast<WaylandConnection*>(data);
            if (self->onGlobal) self->onGlobal({name, interface, version});
        },
        [](void* data, wl_registry*, uint32_t name) {
            auto* self = static_cast<WaylandConnection*>(data);
            if (self->onGlobalRemoved) self->onGlobalRemoved(name);
        },
    };
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &kListener, this);
    watch_ = reactor_.watch(wl_display_get_fd(display_), EPOLLIN, [this](uint32_t) { read(); });
    flush();
    return true;
}

void WaylandConnection::disconnect() {
    if (!display_) return;
    reactor_.unwatch(watch_);
    for (Sync* sync : syncs_) {
        wl_callback_destroy(sync->callback);
        delete sync;
    }
    syncs_.clear();
    wl_registry_destroy(registry_);
    wl_display_disconnect(display_);
    registry_ = nullptr;
    display_ = nullptr;
}

void WaylandConnection::lost() {
    if (onDisconnected) onDisconnected();
}

void WaylandConnection::sync(std::function<void()> done) {
    if (!display_) return;
    static constexpr wl_callback_listener kListener{[](void* data, wl_callback* callback, uint32_t) {
        auto* sync = static_cast<Sync*>(data);
        std::erase(sync->self->syncs_, sync);
        wl_callback_destroy(callback);
        const auto run = std::move(sync->done);
        delete sync;
        run();
    }};
    auto* sync = new Sync{this, wl_display_sync(display_), std::move(done)};
    syncs_.push_back(sync);
    wl_callback_add_listener(sync->callback, &kListener, sync);
    flush();
}

void* WaylandConnection::bind(const Global& global, const wl_interface* interface, uint32_t maxVersion) {
    const uint32_t version = std::min({global.version, maxVersion, uint32_t(interface->version)});
    return wl_registry_bind(registry_, global.name, interface, version);
}

void WaylandConnection::flush() {
    if (!display_ || reading_) return;
    const bool full = wl_display_flush(display_) < 0 && errno == EAGAIN;
    reactor_.modify(watch_, full ? EPOLLIN | EPOLLOUT : EPOLLIN);
    // A broken connection makes the socket readable, so read() finds out
}

void WaylandConnection::read() {
    reading_ = true;
    bool ok = true;
    while (ok && wl_display_prepare_read(display_) != 0) ok = wl_display_dispatch_pending(display_) >= 0;
    if (ok) ok = wl_display_read_events(display_) >= 0 || errno == EAGAIN;
    if (ok) ok = wl_display_dispatch_pending(display_) >= 0;
    reading_ = false;
    if (!ok || wl_display_get_error(display_) != 0) {
        reactor_.unwatch(watch_); // a dead socket stays readable forever
        lost();
        return;
    }
    flush();
}

} // namespace os_services
