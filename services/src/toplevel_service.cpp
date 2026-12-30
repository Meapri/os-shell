#include "os_services/toplevel_service.hpp"

#include "hyprland-toplevel-mapping-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"

#include <wayland-client.h>

#include <algorithm>
#include <cstdio>

namespace os_services {

struct ToplevelService::Handle {
    ToplevelService* self;
    zwlr_foreign_toplevel_handle_v1* proxy;
    hyprland_toplevel_window_mapping_handle_v1* mapping = nullptr;
    Toplevel info;
    Toplevel next; // collects events until "done"
    bool announced = false;
};

struct ToplevelService::Listeners {
    static Handle* of(void* data) { return static_cast<Handle*>(data); }

    static constexpr zwlr_foreign_toplevel_handle_v1_listener kHandle{
        .title = [](void* d, zwlr_foreign_toplevel_handle_v1*, const char* title) { of(d)->next.title = title; },
        .app_id = [](void* d, zwlr_foreign_toplevel_handle_v1*, const char* appId) { of(d)->next.appId = appId; },
        .output_enter = [](void*, zwlr_foreign_toplevel_handle_v1*, wl_output*) {},
        .output_leave = [](void*, zwlr_foreign_toplevel_handle_v1*, wl_output*) {},
        .state = [](void* d, zwlr_foreign_toplevel_handle_v1*, wl_array* states) {
            Toplevel& t = of(d)->next;
            t.activated = t.minimized = t.maximized = t.fullscreen = false;
            const auto* values = static_cast<const uint32_t*>(states->data);
            for (size_t i = 0; i < states->size / sizeof(uint32_t); i++) {
                switch (values[i]) {
                case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED: t.activated = true; break;
                case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED: t.minimized = true; break;
                case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED: t.maximized = true; break;
                case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN: t.fullscreen = true; break;
                }
            }
        },
        .done = [](void* d, zwlr_foreign_toplevel_handle_v1*) {
            Handle* h = of(d);
            h->next.address = h->info.address;
            h->info = h->next;
            if (!h->announced) {
                h->announced = true;
                h->self->opened.emit(h->info);
            }
            h->self->changedSoon();
        },
        .closed = [](void* d, zwlr_foreign_toplevel_handle_v1*) { of(d)->self->removeHandle(of(d)); },
        .parent = [](void* d, zwlr_foreign_toplevel_handle_v1*, zwlr_foreign_toplevel_handle_v1* parent) {
            Handle* h = of(d);
            h->next.parent = 0;
            for (const auto& other : h->self->handles_)
                if (parent && other->proxy == parent) h->next.parent = other->info.id;
        },
    };

    static constexpr hyprland_toplevel_window_mapping_handle_v1_listener kMapping{
        .window_address = [](void* d, hyprland_toplevel_window_mapping_handle_v1* proxy, uint32_t high, uint32_t low) {
            Handle* h = of(d);
            char text[24];
            std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(high) << 32 | low);
            h->info.address = h->next.address = text;
            hyprland_toplevel_window_mapping_handle_v1_destroy(proxy);
            h->mapping = nullptr;
            h->self->changedSoon();
        },
        .failed = [](void* d, hyprland_toplevel_window_mapping_handle_v1* proxy) {
            hyprland_toplevel_window_mapping_handle_v1_destroy(proxy);
            of(d)->mapping = nullptr;
        },
    };

    static constexpr zwlr_foreign_toplevel_manager_v1_listener kManager{
        .toplevel = [](void* d, zwlr_foreign_toplevel_manager_v1*, zwlr_foreign_toplevel_handle_v1* proxy) {
            auto* self = static_cast<ToplevelService*>(d);
            auto handle = std::make_unique<Handle>();
            handle->self = self;
            handle->proxy = proxy;
            handle->info.id = handle->next.id = ++self->lastId_;
            zwlr_foreign_toplevel_handle_v1_add_listener(proxy, &kHandle, handle.get());
            self->requestAddress(handle.get());
            self->handles_.push_back(std::move(handle));
        },
        .finished = [](void* d, zwlr_foreign_toplevel_manager_v1* proxy) {
            zwlr_foreign_toplevel_manager_v1_destroy(proxy);
            static_cast<ToplevelService*>(d)->manager_ = nullptr;
        },
    };
};

ToplevelService::ToplevelService(std::string display) : display_(std::move(display)) {
    wayland_.onGlobal = [this](const WaylandConnection::Global& g) {
        if (g.interface == zwlr_foreign_toplevel_manager_v1_interface.name && !manager_) {
            manager_ = static_cast<zwlr_foreign_toplevel_manager_v1*>(
                wayland_.bind(g, &zwlr_foreign_toplevel_manager_v1_interface, 3));
            zwlr_foreign_toplevel_manager_v1_add_listener(manager_, &Listeners::kManager, this);
        } else if (g.interface == wl_seat_interface.name && !seat_) {
            // Version 1 without capabilities bound: only activate() needs it
            seat_ = static_cast<wl_seat*>(wayland_.bind(g, &wl_seat_interface, 1));
        } else if (g.interface == hyprland_toplevel_mapping_manager_v1_interface.name && !mapping_) {
            mapping_ = static_cast<hyprland_toplevel_mapping_manager_v1*>(
                wayland_.bind(g, &hyprland_toplevel_mapping_manager_v1_interface, 1));
            for (const auto& handle : handles_) requestAddress(handle.get());
        }
    };
    wayland_.onDisconnected = [this] {
        teardown();
        changed.emit();
    };
}

ToplevelService::~ToplevelService() { teardown(); }

bool ToplevelService::start() {
    teardown();
    if (!wayland_.connect(display_)) return false;
    // Globals first, then the windows that binding the manager announces, then their addresses
    wayland_.sync([this] {
        wayland_.sync([this] {
            wayland_.sync([this] {
                ready_ = true;
                changedSoon();
            });
        });
    });
    return true;
}

void ToplevelService::teardown() {
    if (!wayland_) return;
    reactor_.cancel(changeTimer_);
    changeTimer_ = 0;
    ready_ = false;
    for (const auto& handle : handles_) {
        if (handle->mapping) hyprland_toplevel_window_mapping_handle_v1_destroy(handle->mapping);
        zwlr_foreign_toplevel_handle_v1_destroy(handle->proxy);
    }
    handles_.clear();
    if (mapping_) hyprland_toplevel_mapping_manager_v1_destroy(mapping_);
    if (manager_) zwlr_foreign_toplevel_manager_v1_destroy(manager_);
    if (seat_) wl_seat_destroy(seat_);
    mapping_ = nullptr;
    manager_ = nullptr;
    seat_ = nullptr;
    wayland_.disconnect();
}

void ToplevelService::requestAddress(Handle* handle) {
    if (!mapping_ || handle->mapping || !handle->info.address.empty()) return;
    handle->mapping = hyprland_toplevel_mapping_manager_v1_get_window_for_toplevel_wlr(mapping_, handle->proxy);
    hyprland_toplevel_window_mapping_handle_v1_add_listener(handle->mapping, &Listeners::kMapping, handle);
}

void ToplevelService::removeHandle(Handle* handle) {
    const auto it = std::find_if(handles_.begin(), handles_.end(), [handle](const auto& h) { return h.get() == handle; });
    if (it == handles_.end()) return;
    const std::unique_ptr<Handle> gone = std::move(*it);
    handles_.erase(it);
    for (const auto& other : handles_)
        if (other->info.parent == gone->info.id) other->info.parent = other->next.parent = 0;
    if (gone->mapping) hyprland_toplevel_window_mapping_handle_v1_destroy(gone->mapping);
    zwlr_foreign_toplevel_handle_v1_destroy(gone->proxy);
    if (gone->announced) closed.emit(gone->info.id);
    changedSoon();
}

// A focus change touches two windows; listeners hear about it once
void ToplevelService::changedSoon() {
    if (changeTimer_) return;
    changeTimer_ = reactor_.after(0, [this] {
        changeTimer_ = 0;
        changed.emit();
    });
}

ToplevelService::Handle* ToplevelService::find(uint32_t id) const {
    for (const auto& handle : handles_)
        if (handle->info.id == id) return handle.get();
    return nullptr;
}

std::vector<const Toplevel*> ToplevelService::windows() const {
    std::vector<const Toplevel*> out;
    for (const auto& handle : handles_)
        if (handle->announced) out.push_back(&handle->info);
    return out;
}

const Toplevel* ToplevelService::window(uint32_t id) const {
    const Handle* handle = find(id);
    return handle && handle->announced ? &handle->info : nullptr;
}

const Toplevel* ToplevelService::byAddress(const std::string& address) const {
    for (const auto& handle : handles_)
        if (handle->announced && !address.empty() && handle->info.address == address) return &handle->info;
    return nullptr;
}

const Toplevel* ToplevelService::active() const {
    for (const auto& handle : handles_)
        if (handle->announced && handle->info.activated) return &handle->info;
    return nullptr;
}

bool ToplevelService::activate(uint32_t id) {
    const Handle* h = find(id);
    if (!h || !seat_) return false;
    zwlr_foreign_toplevel_handle_v1_activate(h->proxy, seat_);
    wayland_.flush();
    return true;
}

bool ToplevelService::close(uint32_t id) {
    const Handle* h = find(id);
    if (!h) return false;
    zwlr_foreign_toplevel_handle_v1_close(h->proxy);
    wayland_.flush();
    return true;
}

bool ToplevelService::setMinimized(uint32_t id, bool minimized) {
    const Handle* h = find(id);
    if (!h) return false;
    if (minimized) zwlr_foreign_toplevel_handle_v1_set_minimized(h->proxy);
    else zwlr_foreign_toplevel_handle_v1_unset_minimized(h->proxy);
    wayland_.flush();
    return true;
}

bool ToplevelService::setMaximized(uint32_t id, bool maximized) {
    const Handle* h = find(id);
    if (!h) return false;
    if (maximized) zwlr_foreign_toplevel_handle_v1_set_maximized(h->proxy);
    else zwlr_foreign_toplevel_handle_v1_unset_maximized(h->proxy);
    wayland_.flush();
    return true;
}

bool ToplevelService::setFullscreen(uint32_t id, bool fullscreen) {
    const Handle* h = find(id);
    if (!h || zwlr_foreign_toplevel_handle_v1_get_version(h->proxy) < 2) return false;
    if (fullscreen) zwlr_foreign_toplevel_handle_v1_set_fullscreen(h->proxy, nullptr);
    else zwlr_foreign_toplevel_handle_v1_unset_fullscreen(h->proxy);
    wayland_.flush();
    return true;
}

} // namespace os_services
