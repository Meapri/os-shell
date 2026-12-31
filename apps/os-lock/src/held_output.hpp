#pragma once

#include "UiUiLinux/IprVulkanSurfaceBackend.h"
#include "Vulkan/LayerRenderer.h"
#include "Vulkan/RenderOutput.h"

#include <memory>
#include <utility>

namespace os_lock {

// A surface that is ready before anybody may see it. Its first frame takes 25 ms and more: the wallpaper, every glyph and
// every glass for the first time. Until `release` all of it is drawn beside the screen, and the surface stays without a
// picture, which for a lock surface means that the desktop is still there. After that a frame is as quick as any other.
class HeldOutput final : public uiui::wayland::LayerTreeOutput {
public:
    explicit HeldOutput(std::shared_ptr<ipr::vulkan::Device> device) : device_(std::move(device)), surface_(device_) {}

    void release() {
        if (!std::exchange(held_, false)) return;
        // Owned by `surface_`, like the renderer it is given to
        surface_.vulkanRenderer().setOutput({std::shared_ptr<void>(), &surface_.windowOutput()});
    }

    ipr::LayerRenderer &renderer() override { return surface_.renderer(); }
    bool attachWayland(wl_display *display, wl_surface *surface, int32_t width, int32_t height) override {
        if (!surface_.attachWayland(display, surface, width, height)) return false;
        drawBeside(width, height);
        return true;
    }
    void resizeWayland(int32_t width, int32_t height) override {
        surface_.resizeWayland(width, height);
        drawBeside(width, height);
    }
    void detachWayland() override { surface_.detachWayland(); }
    bool isAttached() const override { return surface_.isAttached(); }
    void setRenderScale(double scale) override { surface_.setRenderScale(scale); }
    void setNeedsRedraw() override { surface_.setNeedsRedraw(); }
    bool needsRedraw() const override { return surface_.needsRedraw(); }
    // False as long as it is held: nothing was presented
    bool renderAndPresent() override { return surface_.renderAndPresent(); }
    bool hasPendingWork() const override { return surface_.hasPendingWork(); }
    void pollCompletedWork() override { surface_.pollCompletedWork(); }

private:
    void drawBeside(int32_t width, int32_t height) {
        if (!held_) return;
        surface_.vulkanRenderer().setOutput(std::make_shared<ipr::vulkan::OffscreenOutput>(
            *device_, static_cast<uint32_t>(width), static_cast<uint32_t>(height), surface_.windowOutput().format()
        ));
    }

    std::shared_ptr<ipr::vulkan::Device> device_;
    uiui::wayland::IprVulkanSurfaceBackend surface_;
    bool held_ = true;
};

} // namespace os_lock
