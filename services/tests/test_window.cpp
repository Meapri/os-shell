// A plain Wayland window of one colour: test_window <app-id> <title> <RRGGBB> [blink]
// "blink" moves on to another colour every 50 ms. Exits when it is closed.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>

#include "xdg-shell-client-protocol.h"

namespace {

wl_compositor* compositor;
wl_shm* shm;
xdg_wm_base* wm;
wl_surface* surface;
int width = 400, height = 300;
uint32_t color;
bool running = true, configured = false;

void draw() {
    const size_t size = size_t(width) * height * 4;
    const int fd = memfd_create("window", MFD_CLOEXEC);
    if (ftruncate(fd, off_t(size)) != 0) exit(1);
    auto* pixels = static_cast<uint32_t*>(mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    for (size_t i = 0; i < size / 4; i++) pixels[i] = 0xff000000u | color;
    munmap(pixels, size);
    wl_shm_pool* pool = wl_shm_create_pool(shm, fd, int(size));
    wl_buffer* buffer = wl_shm_pool_create_buffer(pool, 0, width, height, width * 4, WL_SHM_FORMAT_XRGB8888);
    static const wl_buffer_listener release{[](void*, wl_buffer* b) { wl_buffer_destroy(b); }};
    wl_buffer_add_listener(buffer, &release, nullptr);
    wl_shm_pool_destroy(pool);
    close(fd);
    wl_surface_attach(surface, buffer, 0, 0);
    wl_surface_damage_buffer(surface, 0, 0, width, height);
    wl_surface_commit(surface);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    color = uint32_t(std::stoul(argv[3], nullptr, 16));
    const bool blink = argc > 4;
    wl_display* display = wl_display_connect(nullptr);
    if (!display) return 1;
    static const wl_registry_listener globals{
        [](void*, wl_registry* r, uint32_t name, const char* interface, uint32_t) {
            const auto bind = [&](const wl_interface* i, uint32_t v) { return wl_registry_bind(r, name, i, v); };
            if (!strcmp(interface, "wl_compositor")) compositor = static_cast<wl_compositor*>(bind(&wl_compositor_interface, 4));
            if (!strcmp(interface, "wl_shm")) shm = static_cast<wl_shm*>(bind(&wl_shm_interface, 1));
            if (!strcmp(interface, "xdg_wm_base")) wm = static_cast<xdg_wm_base*>(bind(&xdg_wm_base_interface, 1));
        },
        [](void*, wl_registry*, uint32_t) {}};
    wl_registry_add_listener(wl_display_get_registry(display), &globals, nullptr);
    wl_display_roundtrip(display);
    static const xdg_wm_base_listener ping{[](void*, xdg_wm_base* w, uint32_t serial) { xdg_wm_base_pong(w, serial); }};
    xdg_wm_base_add_listener(wm, &ping, nullptr);
    surface = wl_compositor_create_surface(compositor);
    xdg_surface* xdg = xdg_wm_base_get_xdg_surface(wm, surface);
    static const xdg_surface_listener configure{[](void*, xdg_surface* s, uint32_t serial) {
        xdg_surface_ack_configure(s, serial);
        configured = true;
        draw();
    }};
    xdg_surface_add_listener(xdg, &configure, nullptr);
    xdg_toplevel* toplevel = xdg_surface_get_toplevel(xdg);
    static const xdg_toplevel_listener events{
        [](void*, xdg_toplevel*, int32_t w, int32_t h, wl_array*) {
            if (w > 0 && h > 0) width = w, height = h;
        },
        [](void*, xdg_toplevel*) { running = false; },
        [](void*, xdg_toplevel*, int32_t, int32_t) {},
        [](void*, xdg_toplevel*, wl_array*) {}};
    xdg_toplevel_add_listener(toplevel, &events, nullptr);
    xdg_toplevel_set_app_id(toplevel, argv[1]);
    xdg_toplevel_set_title(toplevel, argv[2]);
    wl_surface_commit(surface);
    while (running) {
        while (wl_display_prepare_read(display) != 0) wl_display_dispatch_pending(display);
        wl_display_flush(display);
        pollfd p{wl_display_get_fd(display), POLLIN, 0};
        const int ready = poll(&p, 1, blink ? 50 : -1);
        if (ready > 0) wl_display_read_events(display);
        else wl_display_cancel_read(display);
        if (wl_display_dispatch_pending(display) < 0) return 1;
        if (blink && configured && ready == 0) {
            color = (color + 0x070b13) & 0xffffff;
            draw();
        }
    }
    wl_display_disconnect(display);
}
