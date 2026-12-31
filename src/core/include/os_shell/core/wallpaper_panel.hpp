// Silk behind everything, in greys alone: pearl under a light desktop, graphite under a dark one. Computed once per
// size, scale and appearance. There is no timer and no animation, so it never draws again by itself.
#pragma once

#include "os_shell/core/ui_helpers.hpp"

#include <cstdint>
#include <map>
#include <span>
#include <string>

namespace os_shell::core {

// The painting as opaque BGRA8 rows of `stride` bytes. Exposed for tests.
void renderSilk(std::span<uint8_t> bgra, int width, int height, int stride, bool light);

// How close the lock screen is to the wallpaper, and how long the way back to the desktop takes. os-lock and the
// shell each move their own copy of the picture, at the same time and with the same spring.
inline constexpr double kLockZoom = 1.06;
inline constexpr double kLockZoomSettle = 0.72;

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
    // The lock screen shows the same picture from a little closer. `prepare` takes that view while the lock still
    // covers it, and `play` steps back to the desktop's.
    void prepareUnlockReveal();
    void playUnlockReveal();
    // As close as the lock screen shows it, together with os-lock's curtain
    void playLockConceal();

    // The surface on an output, by connector name; the first one for an empty name
    uiui::LinuxHost *host(const std::string &output = {}) const;

private:
    ShellContext &context_;
    std::map<std::string, std::unique_ptr<uiui::LinuxHost>> hosts_;
    std::map<std::string, std::weak_ptr<uiui::View>> pictures_;
    bool light_, visible_ = true;
};

} // namespace os_shell::core
