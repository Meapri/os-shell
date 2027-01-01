// What makes a click beside an open popup close it: a surface without anything on it over every output, below the
// popups. It is one transparent pixel that the compositor stretches, it is mapped only while a popup is open, and
// it leaves the taskbar alone, so its buttons keep working.
#pragma once

#include "UiUiLinux/LinuxSurface.h"
#include "UiUiLinux/WaylandApp.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace os_shell {

class ClickCatcher final : uiui::wayland::SurfaceDelegate {
public:
    // Before any popup was shown: surfaces of one layer keep the order of their creation for good, also while
    // they are hidden, and the popups have to lie above these.
    ClickCatcher(uiui::wayland::WaylandApp &app, std::function<void()> onClick);
    ~ClickCatcher() override;

    void arm();
    void disarm();
    bool isArmed() const { return armed_; }
    // Whether it has to lie there: while a popup is open that does not take every click itself. Both are sets of bits.
    static constexpr bool isNeeded(unsigned openPopups, unsigned takingEveryClick) { return openPopups & ~takingEveryClick; }
    // What is left of an output around the hole
    static std::vector<uiui::wayland::Rect> around(uiui::wayland::Size output, const uiui::wayland::Rect &hole) {
        const double width = output.width, height = output.height;
        const double left = std::clamp(hole.x, 0.0, width), right = std::clamp(hole.x + hole.width, 0.0, width);
        const double top = std::clamp(hole.y, 0.0, height), bottom = std::clamp(hole.y + hole.height, 0.0, height);
        std::vector<uiui::wayland::Rect> region{{0, 0, width, top}, {0, bottom, width, height - bottom},
                                                {0, top, left, bottom - top}, {right, top, width - right, bottom - top}};
        std::erase_if(region, [](const auto &r) { return r.width <= 0 || r.height <= 0; });
        return region;
    }
    // After outputs came or went
    void syncOutputs();
    // The part of an output that stays with what is below
    void setHole(const std::string &output, const uiui::wayland::Rect &hole);

private:
    class Pixel;
    void applyRegion();

    bool surfaceUpdate(uiui::wayland::LinuxSurface &, const uiui::wayland::FrameInfo &) override { return false; }
    void surfacePointer(uiui::wayland::LinuxSurface &, const uiui::wayland::PointerInput &) override;
    void surfaceDidResize(uiui::wayland::LinuxSurface &) override { applyRegion(); }

    uiui::wayland::WaylandApp &app_;
    std::function<void()> onClick_;
    std::map<std::string, std::unique_ptr<uiui::wayland::LinuxSurface>> surfaces_; // by output
    std::string holeOutput_;
    uiui::wayland::Rect hole_;
    bool armed_ = false;
};

} // namespace os_shell
