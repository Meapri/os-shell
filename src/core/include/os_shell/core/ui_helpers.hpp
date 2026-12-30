// What every panel is built from: glass the compositor draws, neutral ink on it, and uiui's own label, symbol and
// button.
#pragma once

#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "os_shell/shell_context.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace os_shell::core {

// The pixels of a service's icon as a UiUi image that is `scale` pixels per point. Null for a null or
// malformed image. Retains the shared RGBA image and converts on demand into the renderer's staging buffer,
// avoiding a permanent duplicate BGRA8 copy in CPU RAM.
std::shared_ptr<const uiui::Image> rgbaImageToUiUi(const os_services::ImagePtr &img, double scale = 1.0);

// ---- Measures ----

inline constexpr int kBarHeight = 48;
inline constexpr int kScreenMargin = 8; // from glass to the edge of the screen
inline constexpr int kGlassGap = 8;     // from one piece of glass to the next
inline constexpr double kPillInset = 4; // from the edge of glass to a pill on it

// ---- Tones ----

// Greys only. `light` is the glass, not the theme: what is behind it decides.
namespace tone {
uiui::Color ink(bool light);
uiui::Color sub(bool light);   // smaller writing
uiui::Color part(bool light);  // what is neither writing nor a sign: the filled part of a line
uiui::Color pill(bool light);  // what is chosen lies on it
uiui::Color faint(bool light); // what could be chosen
} // namespace tone

// A tone that follows the glass it is on
uiui::Color ink(uiui::Color (*tone)(bool light));

// The shadow that tells a white pill from white glass
inline constexpr float kPillShadowOpacity = .14f;
inline constexpr double kPillShadowRadius = 3, kPillShadowOffset = 1;

// ---- Glass ----

// Untinted glass. Directly on a panel's transparent background, with nothing drawn below it, LinuxHost gives
// it to lumen-glass and hides UiUi's own material in exactly those frames. Fade it with View::setAlpha: the
// compositor fades with it and rebuilds no blur.
class GlassCard final : public uiui::VisualEffectView {
public:
    explicit GlassCard(uiui::GlassEffectStyle style);
    // Where everything on the glass goes. The backdrop belongs to the compositor, so UiUi's vibrancy would have
    // nothing to sample: in here it is off, and colors are drawn as they are.
    const std::shared_ptr<uiui::View> &content() const { return content_; }

protected:
    void layoutSubviews() override;

private:
    const std::shared_ptr<uiui::View> content_ = std::make_shared<uiui::View>();
};
std::shared_ptr<GlassCard> makeCompositorGlassCard(
    double radius, uiui::GlassEffectStyle style = uiui::GlassEffectStyle::Regular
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

// ---- Writing and signs ----

std::shared_ptr<uiui::Label> makeLabel(
    double pointSize,
    uiui::FontWeight weight,
    uiui::Color (*tone)(bool light) = tone::ink,
    uiui::TextAlignment alignment = uiui::TextAlignment::Left
);

// An SF symbol as a template. Null for an unknown name.
std::shared_ptr<const uiui::Image> symbolImage(
    std::string_view name, double pointSize, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Semibold
);
std::shared_ptr<uiui::ImageView> makeSymbolView(uiui::Color (*tone)(bool light) = tone::ink);
// Shows an image in its own size around a point, on whole pixels
void placeImage(uiui::ImageView &view, std::shared_ptr<const uiui::Image> image, ipr::Point center);

// ---- Buttons ----

// uiui's button on glass. All of it takes clicks, of both mouse buttons; what is seen of it may be smaller.
class PillButton final : public uiui::Button {
public:
    enum class Fill { None, Faint, Pill };

    static std::shared_ptr<PillButton> create(double cornerRadius);

    // Set before the first event. A handler may change this view, but must not remove it: post that.
    std::function<void()> onPrimary, onSecondary;
    std::function<void(bool hovered)> onHover;

    void setImage(std::shared_ptr<const uiui::Image> image); // either an image
    void setText(std::string text);                          // or a word
    void setFill(Fill fill);
    Fill fill() const { return fill_; }
    // What the filling covers, in bounds. All of it at first.
    void setFillInsets(uiui::ButtonInsets insets);

    bool isHovered() const { return hovered_; }
    // Forgets the pointer, for a button that disappears under it
    void resetInteraction();

protected:
    ipr::Rect backgroundRectForBounds(ipr::Rect bounds) const override;
    bool beginTracking(const std::shared_ptr<uiui::Touch> &touch, const uiui::Event &event) override;
    void layoutSubviews() override;

private:
    void apply(const std::function<void(uiui::ButtonConfiguration &)> &change);
    void hoverDidChange(uiui::HoverGestureRecognizer &recognizer);

    Fill fill_ = Fill::None;
    uiui::ButtonInsets fillInsets_{};
    bool hovered_ = false, secondary_ = false;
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
