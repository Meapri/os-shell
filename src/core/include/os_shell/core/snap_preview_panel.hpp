// Shows where a dragged window will land. Hyprland's drag code drives it through `setSnapPreview`. It takes
// no input, and has no surface buffers while there is nothing to show. A moment later its renderer is gone too.
#pragma once

#include "os_shell/core/ui_helpers.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace os_shell::core {

// The box a window gets in a zone, relative to the output, as HyprlandService::snapWindow and hmp.lua place
// it: edges are rounded, not sizes, so neighbours meet. Nothing for "none" and unknown zones.
// "bubble" is the strip where the edge bubbles are, on the left with `bubbleLeft`.
std::optional<uiui::wayland::Rect> snapZoneRect(
    std::string_view zone, uiui::wayland::Size output, os_services::Insets reserved, bool bubbleLeft = false
);
bool isSnapPreviewZone(std::string_view zone); // also "none"
// The sheet of glass that stands for a window there: one margin inside of the place, so that it ends off the edges
// of the screen as all glass does. "bubble" has that margin already.
std::optional<uiui::wayland::Rect> snapPreviewRect(
    std::string_view zone, uiui::wayland::Size output, os_services::Insets reserved, bool bubbleLeft = false
);

// Whether this event of Hyprland ends a preview. Whoever asked for it lives in Hyprland's configuration and forgets the
// drag when that is read again: no "none" would ever come.
constexpr bool endsSnapPreview(std::string_view hyprlandEvent) { return hyprlandEvent == "configreloaded"; }

class SnapPreviewPanel final : public PanelInterface {
public:
    explicit SnapPreviewPanel(ShellContext &context);
    ~SnapPreviewPanel() override;

    // "left", "right", "top-left", "top-right", "bottom-left", "bottom-right", "maximize" (or "top"),
    // "center", "bubble" or "none". Anything else counts as "none". "none" unmaps at once.
    void setZone(const std::string &zone);
    const std::string &zone() const { return zone_; }
    // What an always-visible bar takes from each edge: the same as HyprlandService::setReserved
    void setReserved(os_services::Insets reserved);

    void setAppearance(bool lightMode) override;
    // False clears the zone
    void setVisible(bool visible) override;
    bool isVisible() const override;
    void shutdown() override;

    uiui::LinuxHost *host() const { return host_.get(); }
    uint64_t retiredFrames() const { return retiredFrames_; }

private:
    class RootView;
    void ensureHost();
    void retire();
    // A drag from one output to the next may be faster here than the news of the focus
    void follow();

    ShellContext &context_;
    std::unique_ptr<uiui::LinuxHost> host_;
    std::shared_ptr<RootView> root_;
    os_services::Insets reserved_;
    std::string zone_ = "none";
    uint64_t retiredFrames_ = 0;
    bool light_ = true;
    bool shutDown_ = false;
    int changedId_ = 0, eventId_ = 0;
    // A drag along the edges goes through "none" again and again. The renderer stays until that is over, and is not made anew
    // for every zone.
    uiui::wayland::Timer retire_;
};

} // namespace os_shell::core
