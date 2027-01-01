// The ring of window actions around the pointer (Win+/).
#pragma once

#include "os_shell/bar/bar_model.hpp"
#include "os_shell/shell_context.hpp"

#include <functional>
#include <memory>

namespace os_shell::bar {

// Acts on the window that was active when it opened. Sectors take the pointer, the arrow keys with Enter,
// and the digits 1–8; Escape, the hub and a click outside cancel. An action runs once the panel has
// unmapped and Hyprland has given the focus back.
class SpatialRingPanel final : public PanelInterface {
    public:
    explicit SpatialRingPanel(ShellContext &context);
    ~SpatialRingPanel() override;

    // Global logical coordinates, as Hyprland reports the pointer. The ring keeps to the output under
    // them; outside of every output it opens in the middle of the first. Closes it when it is open.
    void openAt(int x, int y);
    void close();
    bool isOpen() const;
    std::function<void(bool open)> onOpenChanged;

    void setAppearance(bool lightMode) override;
    void setVisible(bool visible) override; // on: in the middle of the focused output
    bool isVisible() const override { return isOpen(); }
    void shutdown() override;

    // On the output, in points
    PointD center() const;
    uiui::LinuxHost &host() const;
    uiui::LinuxHost *hostIfCreated() const;
    uint64_t retiredFrames() const;

    private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace os_shell::bar
