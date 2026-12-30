#include "daemon/click_catcher.hpp"

#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <optional>
#include <set>
#include <vector>

namespace os_shell {

namespace wl = uiui::wayland;

namespace {

wl_shm *bindShm(wl_display *display) {
    // A queue of its own, so that nobody else's events run in here
    auto *queue = wl_display_create_queue(display);
    auto *wrapper = static_cast<wl_display *>(wl_proxy_create_wrapper(display));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapper), queue);
    auto *registry = wl_display_get_registry(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    static constexpr wl_registry_listener listener{
        [](void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t) {
            if (std::strcmp(interface, wl_shm_interface.name) == 0) {
                *static_cast<wl_shm **>(data) = static_cast<wl_shm *>(wl_registry_bind(registry, name, &wl_shm_interface, 1));
            }
        },
        [](void *, wl_registry *, uint32_t) {},
    };
    wl_shm *shm = nullptr;
    wl_registry_add_listener(registry, &listener, &shm);
    wl_display_roundtrip_queue(display, queue);
    wl_registry_destroy(registry);
    if (shm) wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(shm), nullptr);
    wl_event_queue_destroy(queue);
    return shm;
}

} // namespace

// One transparent pixel. LinuxSurface has set the viewport, so it covers the surface whatever its size.
class ClickCatcher::Pixel final : public wl::VulkanSurfaceOutput {
public:
    ~Pixel() override {
        if (buffer_) wl_buffer_destroy(buffer_);
    }

    bool attachWayland(wl_display *display, wl_surface *surface, int32_t, int32_t) override {
        if (!buffer_) makeBuffer(display);
        surface_ = buffer_ ? surface : nullptr;
        return surface_ != nullptr;
    }
    void detachWayland() override { surface_ = nullptr; }
    bool isAttached() const override { return surface_ != nullptr; }
    void resizeWayland(int32_t, int32_t) override { needsRedraw_ = true; }
    void setRenderScale(double) override {}
    void setNeedsRedraw() override { needsRedraw_ = true; }
    bool needsRedraw() const override { return needsRedraw_; }
    bool renderAndPresent() override {
        wl_surface_attach(surface_, buffer_, 0, 0);
        wl_surface_damage_buffer(surface_, 0, 0, 1, 1);
        wl_surface_commit(surface_);
        needsRedraw_ = false;
        return true;
    }

private:
    void makeBuffer(wl_display *display) {
        wl_shm *shm = bindShm(display);
        if (!shm) return;
        // New memory is zero, and so is a transparent pixel
        if (const int fd = memfd_create("os-shell-pixel", MFD_CLOEXEC); fd >= 0) {
            if (ftruncate(fd, 4) == 0) {
                auto *pool = wl_shm_create_pool(shm, fd, 4);
                buffer_ = wl_shm_pool_create_buffer(pool, 0, 1, 1, 4, WL_SHM_FORMAT_ARGB8888);
                wl_shm_pool_destroy(pool);
            }
            close(fd);
        }
        wl_shm_destroy(shm);
    }

    wl_surface *surface_ = nullptr;
    wl_buffer *buffer_ = nullptr;
    bool needsRedraw_ = true;
};

ClickCatcher::ClickCatcher(wl::WaylandApp &app, std::function<void()> onClick) : app_(app), onClick_(std::move(onClick)) {
    syncOutputs();
}

ClickCatcher::~ClickCatcher() = default;

void ClickCatcher::syncOutputs() {
    std::set<std::string> present;
    for (const auto &output : app_.outputs()) {
        present.insert(output.name);
        auto &surface = surfaces_[output.name];
        if (surface) continue;
        surface = wl::LinuxSurface::createLayer(
            app_,
            {.nameSpace = "os-click-catcher",
             .output = output.name,
             .layer = wl::Layer::Top,
             .anchors = wl::AnchorTop | wl::AnchorBottom | wl::AnchorLeft | wl::AnchorRight,
             .size = {},
             .exclusiveZone = -1,
             .margins = {},
             .keyboard = wl::KeyboardInteractivity::None},
            std::make_unique<Pixel>(), *this
        );
        // Takes its place among the layers. Nothing is mapped before the compositor has answered.
        surface->show();
        if (!armed_) surface->hide();
    }
    std::erase_if(surfaces_, [&](const auto &entry) { return !present.contains(entry.first); });
    applyRegion();
}

void ClickCatcher::arm() {
    armed_ = true;
    applyRegion();
    for (const auto &[output, surface] : surfaces_) surface->show();
}

void ClickCatcher::disarm() {
    armed_ = false;
    for (const auto &[output, surface] : surfaces_) surface->hide();
}

void ClickCatcher::setHole(const std::string &output, const wl::Rect &hole) {
    if (output == holeOutput_ && hole == hole_) return;
    holeOutput_ = output;
    hole_ = hole;
    applyRegion();
}

void ClickCatcher::applyRegion() {
    for (const auto &[output, surface] : surfaces_) {
        const double width = surface->size().width, height = surface->size().height;
        if (output != holeOutput_) {
            surface->setInputRegion(std::nullopt);
            continue;
        }
        const double left = std::clamp(hole_.x, 0.0, width), right = std::clamp(hole_.x + hole_.width, 0.0, width);
        const double top = std::clamp(hole_.y, 0.0, height), bottom = std::clamp(hole_.y + hole_.height, 0.0, height);
        const wl::Rect around[] = {{0, 0, width, top}, {0, bottom, width, height - bottom},
                                   {0, top, left, bottom - top}, {right, top, width - right, bottom - top}};
        std::vector<wl::Rect> region;
        std::ranges::copy_if(around, std::back_inserter(region), [](const wl::Rect &r) { return r.width > 0 && r.height > 0; });
        surface->setInputRegion(region);
    }
}

void ClickCatcher::surfacePointer(wl::LinuxSurface &, const wl::PointerInput &input) {
    if (armed_ && input.kind == wl::PointerInput::Kind::Press) onClick_();
}

} // namespace os_shell
