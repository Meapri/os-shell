// Silk behind everything, in greys alone: pearl under a light desktop, graphite under a dark one. Computed once per
// size, scale and appearance. There is no timer and no animation, so it never draws again by itself.
#pragma once

#include "os_shell/core/ui_helpers.hpp"

#include <cstdint>
#include <map>
#include <span>
#include <string>

namespace os_shell::core {

// The painting as opaque BGRA8 rows of `stride` bytes, for the lock screen and the tests. `shade`: how much of its light is
// missing, 0 to 1. The desktop has none in its picture: liquid-glass-engine lays one over it.
void renderSilk(std::span<uint8_t> bgra, int width, int height, int stride, bool light, float shade = 0);

class WallpaperPanel final : public PanelInterface {
public:
    // One surface per output. Shown at once.
    explicit WallpaperPanel(ShellContext &context);
    ~WallpaperPanel() override;

    // After outputs came or went: call it from WaylandApp::setOutputsChangedHandler.
    void syncOutputs();

    void setAppearance(bool lightMode) override;
    void setVisible(bool visible) override;
    bool isVisible() const override { return visible_; }
    void shutdown() override;

    // The surface on an output, by connector name; the first one for an empty name
    uiui::LinuxHost *host(const std::string &output = {}) const;

private:
    ShellContext &context_;
    std::map<std::string, std::unique_ptr<uiui::LinuxHost>> hosts_;
    bool light_, visible_ = true;
};

} // namespace os_shell::core
