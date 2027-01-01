// What is behind everything: a picture of one's own (wallpaperFile), or else silk in greys alone, pearl under a light
// desktop and graphite under a dark one. Painted once per size and scale, the silk also per appearance. There is no
// timer and no animation, so it never draws again by itself.
#pragma once

#include "os_shell/core/ui_helpers.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>

namespace os_shell::core {

// The painting as opaque BGRA8 rows of `stride` bytes, for the lock screen and the tests. `shade`: how much of its light is
// missing, 0 to 1. The desktop has none in its picture: liquid-glass-engine lays one over it.
void renderSilk(std::span<uint8_t> bgra, int width, int height, int stride, bool light, float shade = 0);

// The picture to show instead: $XDG_CONFIG_HOME/os-shell/wallpaper, a PNG or JPEG file or a link to one, or the file that
// OS_SHELL_WALLPAPER names. Empty for the silk: there is none, or that says "silk".
std::string wallpaperFile();

// Reads the picture. While somebody has it, renderWallpaper does not read it again. Null for the silk.
std::shared_ptr<const uiui::Image> loadWallpaper();

// The desktop's wallpaper, as renderSilk: the picture, cut to the shape of the screen around its middle, or the silk where
// that cannot be read. True for a picture, which is the same in the light and the dark.
bool renderWallpaper(std::span<uint8_t> bgra, int width, int height, int stride, bool light, float shade = 0);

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
    void scheduleTrim();
    void trimWhenSettled();

    ShellContext &context_;
    std::map<std::string, std::unique_ptr<uiui::LinuxHost>> hosts_;
    uiui::wayland::Timer trimTimer_;
    int trimTries_ = 0;
    bool light_, visible_ = true;
};

} // namespace os_shell::core
