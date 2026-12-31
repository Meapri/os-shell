#include "OwnTitleBar.h"
#include "kde-server-decoration-client-protocol.h"
#include <wayland-client.h>
#include <cstring>

// The window is not mapped yet, so the compositor knows before it shows it. The queue is separate because
// UiUi's own handlers must not run from here.
void OwnTitleBarOutput::declare(wl_display *display, wl_surface *surface) {
    release();
    queue_ = wl_display_create_queue(display);
    auto *wrapped = static_cast<wl_display *>(wl_proxy_create_wrapper(display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapped), queue_);
    wl_registry *registry = wl_display_get_registry(wrapped);
    wl_proxy_wrapper_destroy(wrapped);
    static const wl_registry_listener globals{
        [](void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t) {
            auto &manager = *static_cast<org_kde_kwin_server_decoration_manager **>(data);
            if (!manager && !std::strcmp(interface, org_kde_kwin_server_decoration_manager_interface.name))
                manager = static_cast<org_kde_kwin_server_decoration_manager *>(
                    wl_registry_bind(registry, name, &org_kde_kwin_server_decoration_manager_interface, 1));
        },
        [](void *, wl_registry *, uint32_t) {},
    };
    wl_registry_add_listener(registry, &globals, &manager_);
    wl_display_roundtrip_queue(display, queue_);
    wl_registry_destroy(registry);
    if (!manager_) return release(); // no compositor-side bars, nothing to decline
    decoration_ = org_kde_kwin_server_decoration_manager_create(manager_, surface);
    org_kde_kwin_server_decoration_request_mode(decoration_, ORG_KDE_KWIN_SERVER_DECORATION_MODE_CLIENT);
}

void OwnTitleBarOutput::release() {
    if (decoration_) org_kde_kwin_server_decoration_release(decoration_);
    if (manager_) org_kde_kwin_server_decoration_manager_destroy(manager_);
    if (queue_) wl_event_queue_destroy(queue_);
    decoration_ = nullptr;
    manager_ = nullptr;
    queue_ = nullptr;
}
