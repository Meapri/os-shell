// Window controls for the pointer, on every window, borderless ones too. Touching the top corner of the
// focused window opens an opaque [ — □ × ] pill; resting on □ opens the snap layouts below it.
//
// The surface is just large enough for both and moves with the window. While it is closed it takes input
// only in a 120x10 strip flush with the window's corner, and draws nothing but a faint grip there.
#pragma once

#include "os_shell/core/ui_helpers.hpp"

#include <optional>
#include <string>
#include <vector>

namespace os_shell::core {

// Where everything is, in points: the surface on its output, the rest inside the surface.
struct CornerControlsLayout {
    static constexpr int kStripWidth = 120, kStripHeight = 10;
    static constexpr int kPillWidth = 106, kPillHeight = 30;
    static constexpr int kPopoverWidth = 212, kPopoverHeight = 164;

    uiui::wayland::Rect surface, strip, pill, popover;
    bool above = false; // the popover opens upward: the window is too low on the screen
    bool operator==(const CornerControlsLayout &) const = default;

    // `window` is relative to its output, already cut to the part that is on it.
    static CornerControlsLayout make(const uiui::wayland::Rect &window, uiui::wayland::Size output, bool left);
};

class WindowCornerControlsPanel final : public PanelInterface {
public:
    explicit WindowCornerControlsPanel(ShellContext &context);
    ~WindowCornerControlsPanel() override;

    // What the bar takes from each edge, to tell whether a window already fills the work area
    void setReserved(os_services::Insets reserved);
    // Hyprland announces no drag, resize or column swap. While a floating window is focused this looks at
    // its place once per interval, one small request each; 0 turns that off and leaves it to events and
    // the IPC command `syncWindows`.
    void setGeometryPolling(double seconds);

    void setAppearance(bool lightMode) override;
    // False while another overlay is open
    void setVisible(bool visible) override;
    bool isVisible() const override;
    void shutdown() override;

    bool isExpanded() const { return expanded_; }
    bool isPopoverOpen() const { return popoverOpen_; }
    uiui::LinuxHost *host() const { return host_.get(); }
    const CornerControlsLayout &layout() const { return layout_; }

private:
    class RootView;
    struct ZoneCell {
        std::shared_ptr<PressableView> view;
        std::string zone;
    };

    void build();
    std::shared_ptr<uiui::View> makePopover();
    void sync();
    void poll();
    void place();
    void updateInputRegion();
    void updateLayoutIcon();
    void pointerDidMove();
    void pointerDidLeave();
    void expand();
    void collapse(bool disarm);
    void setPopoverOpen(bool open);
    bool isFilled(const os_services::HyprWindow &window) const;
    void snap(const std::string &zone);
    void toggleLayout();
    void act(const std::function<void(os_services::HyprlandService &, const std::string &address)> &action);

    ShellContext &context_;
    std::unique_ptr<uiui::LinuxHost> host_;
    std::shared_ptr<RootView> root_;
    std::shared_ptr<uiui::View> grip_, pill_, popover_;
    std::shared_ptr<uiui::VisualEffectView> popoverGlass_;
    std::shared_ptr<PressableView> park_, layoutButton_, close_;
    std::shared_ptr<uiui::ImageView> layoutIcon_;
    std::shared_ptr<uiui::Label> caption_;
    std::vector<ZoneCell> cells_;

    CornerControlsLayout layout_;
    os_services::Insets reserved_;
    std::string target_;    // the focused window the strip belongs to; empty while there is none
    std::string openedFor_; // the window the pill was opened on
    std::string output_;
    bool left_ = false, enabled_ = true;
    bool expanded_ = false, popoverOpen_ = false;
    int layoutFilled_ = -1;
    // Off for a moment after a click: the next window's pill must not open under a pointer that has just
    // closed this one, or a double click on × would close both.
    bool armed_ = true;
    double pollSeconds_ = 1;
    bool polling_ = false;

    uiui::wayland::Timer hideGrace_, popoverDelay_, popoverGrace_, rearm_, poll_, settle_;
    DeferredCalls deferred_;
    int changedId_ = 0, eventId_ = 0, prefsId_ = 0;
};

} // namespace os_shell::core
