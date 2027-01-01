// What the menus have in common: a panel that comes out of what opened it, and is off the screen when closed.
#pragma once

#include "os_shell/shell_context.hpp"

#include "UiUi/Views/View/View.h"

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace os_shell::menus {

// The output that has the focus, in points
uiui::wayland::Size focusedOutput(const ShellContext &context);
// How tall a panel beside the bar can be there, with its distance at both ends
double roomBesideBar(const ShellContext &context);

// How a panel appears and goes, in seconds
struct Entrance {
    double in = 0.20, out = 0.14;
};

class PanelSurface {
public:
    // `build` fills the view that moves. It runs once, from the constructor. The panel grows out of the edge or the
    // corner it is anchored to, and one without anchors out of its middle. All of it moves as one, so its cards of
    // glass keep their distance. Without an entrance it is there at once.
    PanelSurface(
        ShellContext &context, uiui::wayland::LayerConfig config, const std::function<void(uiui::View &)> &build,
        std::optional<Entrance> entrance = Entrance{}
    );
    ~PanelSurface();
    PanelSurface(const PanelSurface &) = delete;
    PanelSurface &operator=(const PanelSurface &) = delete;

    uiui::LinuxHost &host() const { return *host_; }
    // Pixels per point, for icons
    double displayScale() const;

    // Where the panel goes the next time it is presented
    void setConfig(uiui::wayland::LayerConfig config) { config_ = std::move(config); }
    const uiui::wayland::LayerConfig &config() const { return config_; }
    void setAppearance(bool light);

    void present();
    // Gives up the keyboard and the pointer at once, goes, and hides the surface, which frees its
    // swapchain. `after` runs when the surface is gone and the compositor has moved the focus back.
    void dismiss(std::function<void()> after = {});
    // Right now, also with an entrance. Not from an event of the panel's own views.
    void hideNow();
    // Between present and dismiss
    bool isPresented() const { return presented_; }

    // The part that takes the pointer while presented; nullopt is all of it
    void setInputRegion(std::optional<std::vector<uiui::wayland::Rect>> region);
    const std::optional<std::vector<uiui::wayland::Rect>> &inputRegion() const { return region_; }

    // Runs from the loop, unless the panel is gone by then
    void post(std::function<void()> task);

    // The compositor took the panel away with its output
    std::function<void()> onClosed;
    // The surface is off the screen and its swapchain is gone
    std::function<void()> onHidden;
    // Posted after the surface is hidden and any deferred `after` callbacks have run; safe to destroy this PanelSurface.
    std::function<void()> onIdle;

private:
    void finishHiding();
    void scheduleIdle();
    void resignField();
    ipr::Transform3D away() const;

    ShellContext &context_;
    uiui::wayland::LayerConfig config_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    std::unique_ptr<uiui::LinuxHost> host_;
    std::shared_ptr<uiui::View> content_;
    std::optional<std::vector<uiui::wayland::Rect>> region_;
    std::vector<std::function<void()>> after_;
    // Ends the fade when the compositor sends no frames (a locked or sleeping screen)
    uiui::wayland::Timer deadline_;
    uiui::wayland::Timer afterTimer_;
    int themeListener_ = 0;
    unsigned generation_ = 0;
    bool light_ = true;
    bool presented_ = false;
    std::optional<Entrance> entrance_;
};

} // namespace os_shell::menus
