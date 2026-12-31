#pragma once

#include "UiUiLinux/IprVulkanSurfaceBackend.h"
#include <memory>

struct wl_event_queue;
struct org_kde_kwin_server_decoration;
struct org_kde_kwin_server_decoration_manager;

// IPR's renderer for a window that draws its own title bar, and says so. UiUi asks every compositor for
// server-side decorations, so without this a compositor that has them would put a second bar on top.
class OwnTitleBarOutput final : public uiui::wayland::LayerTreeOutput {
    public:
    explicit OwnTitleBarOutput(std::shared_ptr<ipr::vulkan::Device> device) : inner_(std::move(device)) {}
    ~OwnTitleBarOutput() override { release(); }

    ipr::LayerRenderer &renderer() override { return inner_.renderer(); }
    bool attachWayland(wl_display *display, wl_surface *surface, int32_t width, int32_t height) override {
        declare(display, surface);
        return inner_.attachWayland(display, surface, width, height);
    }
    void resizeWayland(int32_t width, int32_t height) override { inner_.resizeWayland(width, height); }
    void detachWayland() override {
        inner_.detachWayland();
        release();
    }
    bool isAttached() const override { return inner_.isAttached(); }
    void setRenderScale(double scale) override { inner_.setRenderScale(scale); }
    void setNeedsRedraw() override { inner_.setNeedsRedraw(); }
    bool needsRedraw() const override { return inner_.needsRedraw(); }
    bool renderAndPresent() override { return inner_.renderAndPresent(); }
    bool hasPendingWork() const override { return inner_.hasPendingWork(); }
    void pollCompletedWork() override { inner_.pollCompletedWork(); }

    private:
    void declare(wl_display *display, wl_surface *surface);
    void release();

    uiui::wayland::IprVulkanSurfaceBackend inner_;
    wl_event_queue *queue_ = nullptr;
    org_kde_kwin_server_decoration_manager *manager_ = nullptr;
    org_kde_kwin_server_decoration *decoration_ = nullptr;
};
