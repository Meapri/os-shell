// What every panel is built from: glass the compositor draws, neutral ink, icons and a plain pressable view.
#pragma once

#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "os_shell/shell_context.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace ipr {
class ShapeLayer;
} // namespace ipr

namespace os_shell::core {

// The pixels of a service's icon as a UiUi image that is `scale` pixels per point. Null for a null or
// malformed image. Retains the shared RGBA image and converts on demand into the renderer's staging buffer,
// avoiding a permanent duplicate BGRA8 copy in CPU RAM.
std::shared_ptr<const uiui::Image> rgbaImageToUiUi(const os_services::ImagePtr &img, double scale = 1.0);

// ---- Glass ----

// Untinted glass. Directly on a panel's transparent background, with nothing drawn below it, LinuxHost gives
// it to lumen-glass and hides UiUi's own material in exactly those frames. Fade it with View::setAlpha: the
// compositor fades with it and rebuilds no blur. Content goes into contentView().
std::shared_ptr<uiui::VisualEffectView> makeCompositorGlassCard(
    double radius, uiui::GlassEffectStyle style = uiui::GlassEffectStyle::Clear
);

void applyPanelProfile(
    uiui::LinuxHost &host,
    const std::shared_ptr<uiui::VisualEffectView> &card,
    uiui::wayland::GlassProfile profile
);

// Lets PanelHoverRecognizer work in this panel. UiUi drops every hover of a scene that does not draw the
// pointer itself (WindowScene::dispatchHover), and LinuxHost leaves that off. With the pointer locked UiUi
// draws none after all, so only the compositor's cursor is seen, but then it only tells recognizers that ask
// for it. Both are needed until LinuxHost delivers hovers, and harmless afterwards.
void enableHover(uiui::LinuxHost &host);

class PanelHoverRecognizer final : public uiui::HoverGestureRecognizer {
public:
    bool wantsHoverEventsWhilePointerIsLocked() const override { return true; }
};

// A thin veil between the glass and what is written on it. LumenGlass alone leaves white text on dark glass
// over a white window at 2:1; with it every palette ink but the muted one stays above 5:1 over anything.
// Add it before the text, and give it the card's size with setFrame.
std::shared_ptr<uiui::View> makeTextVeil(double radius);

// ---- Ink ----

// A ShellPalette color that follows the panel's appearance: ink(ShellPalette::inkPrimary). It is a fixed
// color in each appearance and never vibrant, so it stays readable over transparent surfaces.
uiui::Color ink(uiui::Color (*color)(bool light));

std::shared_ptr<uiui::Label> makeLabel(
    double pointSize,
    uiui::FontWeight weight,
    uiui::Color (*color)(bool light),
    uiui::TextAlignment alignment = uiui::TextAlignment::Left
);

// An SF symbol drawn in one palette color, centered in its frame. Unknown names show nothing.
std::shared_ptr<uiui::ImageView> makeSymbolView(
    std::string_view name, double pointSize, uiui::Color (*color)(bool light),
    uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium
);
void setSymbol(
    uiui::ImageView &view, std::string_view name, double pointSize,
    uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium
);

// ---- Views ----

// A rounded outline without a filling, inside its bounds.
class OutlineView final : public uiui::View {
public:
    OutlineView(double radius, double width, uiui::Color color);
    void setOutlineColor(uiui::Color color);

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    void update();
    std::shared_ptr<ipr::ShapeLayer> shape_;
    double radius_, width_;
    uiui::Color color_;
};

// A rounded view that knows whether the pointer is over it, and takes clicks of both buttons.
class PressableView : public uiui::View {
public:
    static std::shared_ptr<PressableView> create(double cornerRadius);

    // Set before the first event. A handler may change this view, but must not remove it: post that.
    std::function<void()> onPrimary, onSecondary;
    std::function<void(bool hovered)> onHover;

    struct Fill {
        uiui::Color rest = uiui::Color::clear();
        uiui::Color hovered = uiui::Color::clear();
        uiui::Color pressed = uiui::Color::clear();
    };
    void setFill(Fill fill);
    // Shows the hovered filling also without the pointer
    void setLit(bool lit);
    bool isHovered() const { return hovered_; }
    // Forgets the pointer, for a view that disappears under it
    void resetInteraction();

    void touchesBegan(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesMoved(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesEnded(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesCancelled(const uiui::Touches &touches, const uiui::Event &event) override;

private:
    void hoverDidChange(uiui::HoverGestureRecognizer &recognizer);
    void updateFill();

    Fill fill_;
    bool hovered_ = false, pressed_ = false, lit_ = false, inside_ = false;
    uiui::EventButtonMask button_ = uiui::EventButtonMask::None;
};

// ---- Outputs ----

// Where a monitor lies in the desktop, in points
struct MonitorRect {
    int x = 0, y = 0, width = 0, height = 0;
};
MonitorRect logicalRect(const os_services::HyprMonitor &monitor);
const os_services::HyprMonitor *focusedMonitor(const os_services::HyprlandService *hypr);

// Runs work on the loop later, and not at all once its owner is gone.
class DeferredCalls {
public:
    explicit DeferredCalls(uiui::wayland::EventLoop &loop) : loop_(loop) {}
    void post(std::function<void()> task);
    // Expires with the owner: what a callback that others hold on to checks first
    std::weak_ptr<int> lifetime() const { return alive_; }

private:
    uiui::wayland::EventLoop &loop_;
    std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

} // namespace os_shell::core
