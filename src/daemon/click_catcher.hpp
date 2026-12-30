// What makes a click beside an open popup close it: a surface without anything on it over every output, below the
// popups. It is one transparent pixel that the compositor stretches, it is mapped only while a popup is open, and
// it leaves the taskbar alone, so its buttons keep working.
#pragma once

#include "UiUiLinux/LinuxSurface.h"
#include "UiUiLinux/WaylandApp.h"

#include <functional>
#include <map>
#include <memory>
#include <string>

namespace os_shell {

class ClickCatcher final : uiui::wayland::SurfaceDelegate {
public:
    // Before any popup was shown: surfaces of one layer keep the order of their creation for good, also while
    // they are hidden, and the popups have to lie above these.
    ClickCatcher(uiui::wayland::WaylandApp &app, std::function<void()> onClick);
    ~ClickCatcher() override;

    void arm();
    void disarm();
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
