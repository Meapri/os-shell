// The small set of views the bar's panels are built from. Private to the library.
#pragma once

#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "os_shell/bar/bar_model.hpp"
#include "os_shell/shell_context.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace os_shell::bar::ui {

// ---- Measure and motion ----

// Glass keeps 8 to the edge of the screen and to other glass (kEdgeMargin, kGap). What lies on it keeps 4.
inline constexpr double kInset = 4;
// The corners of a capsule, or of a circle
inline double capsule(double width, double height) { return std::min(width, height) / 2; }
inline bool isCircle(double width, double height, double radius) {
    return std::abs(width - height) <= .5 && radius >= capsule(width, height) - 1e-6;
}

// One curve for all of it: at full speed at once and slower all the way, cubic-bezier(0.23, 1, 0.32, 1) but for a hair.
// It is a spring let go at the speed of its own decay, so one that is interrupted goes on from where it is.
void easeOut(double seconds, const std::function<void()> &changes, double delay = 0);

// ---- Images ----

// The services' RGBA pictures as UiUi images. Null for null.
std::shared_ptr<const uiui::Image> toImage(const os_services::ImagePtr &image, double scale);
// The same for small icons of other programs: one drawn in a single gray takes the view's tint, so that
// neither a white tray icon on light glass nor a dark one on dark glass gets lost.
std::shared_ptr<const uiui::Image> toGlyph(const os_services::ImagePtr &image, double scale);
bool isMonochrome(const os_services::RgbaImage &image);
// Drawn to all four edges, without the margin the icons of a theme have
bool isFullBleed(const os_services::RgbaImage &image);
bool rasterizeForTest(
    const os_services::ImagePtr &image, size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels
);
std::shared_ptr<const uiui::Image> symbol(
    const std::string &name, double points, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium
);

// ---- Colors ----

// Black and white only, in the appearance the glass gives its content: Light is glass over something bright, Dark over
// something dark. One object per color, so setting it twice changes nothing.
namespace color {
const uiui::Color &ink();      // every label and symbol
const uiui::Color &faint();    // the same where nothing can be done
const uiui::Color &mark();     // the dot of what runs
const uiui::Color &hairline(); // between rows
const uiui::Color &pill();     // under whatever is chosen
const uiui::Color &hover();    // under the pointer, dimmer than the pill
const uiui::Color &pressed();
const uiui::Color &inverse();  // on a plate of ink
// Only tests/unit/adaptive_tests.cpp still asks for these names
inline const uiui::Color &muted() { return ink(); }
inline const uiui::Color &sheetVeil() { return pill(); }
inline const uiui::Color &amberSoft() { return pill(); }
} // namespace color

inline ipr::Rect rect(const RectD &r) {
    return {r.x, r.y, r.width, r.height};
}
double displayScale();
// To whole pixels of the display
double snap(double value);
double snapUp(double value);

// ---- Views ----

std::shared_ptr<uiui::Label> label(
    const std::string &text, double points, uiui::FontWeight weight, const uiui::Color &color,
    uiui::TextAlignment alignment = uiui::TextAlignment::Center
);
// Setting what is already there must not cost a redraw
void setText(uiui::Label &label, const std::string &text);
double textWidth(const uiui::Label &label);

// Moves a view only when it is not there yet
void place(uiui::View &view, const RectD &frame);

// A plain rounded rectangle
std::shared_ptr<uiui::View> plate(double radius, const uiui::Color &color, bool circle = false);

// `circle` for what is round to the end; other corners swell out of the sides
void setRadius(uiui::View &view, double radius, bool circle = false);

// UiUi's Regular glass as it is, untinted, which the compositor draws. Nothing is laid over it.
std::shared_ptr<uiui::VisualEffectView> glass(double radius);
// Puts something on it. UiUi's vibrancy is off there: the backdrop is the compositor's, and it would have nothing to sample.
void lay(uiui::VisualEffectView &glass, const std::shared_ptr<uiui::View> &view);

// What is chosen lies on this: a space, the app in front, the button of an open panel, a row, a window.
std::shared_ptr<uiui::View> pill(double radius, bool circle = false);
void lift(uiui::View &view); // its shadow, as faint as the glass's own

// A few characters on a small plate of ink
class Badge final : public uiui::View {
    public:
    static constexpr double kHeight = 14;
    static std::shared_ptr<Badge> create();
    void show(const std::string &text, PointD center); // hides it when there is none

    private:
    std::shared_ptr<uiui::View> plate_;
    std::shared_ptr<uiui::Label> label_;
    std::optional<PointD> lastCenter_;
};

// An image centered in its bounds at its own size, on whole pixels
class IconView final : public uiui::View {
    public:
    static std::shared_ptr<IconView> create(const uiui::Color &tint = color::ink());
    static std::shared_ptr<IconView> create(const std::string &symbol, double points, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);
    void setSymbol(const std::string &name, double points, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);
    void setImage(std::shared_ptr<const uiui::Image> image);
    void setTint(const uiui::Color &color);

    protected:
    void layoutSubviews() override;

    private:
    std::shared_ptr<uiui::ImageView> image_ = std::make_shared<uiui::ImageView>();
    std::string symbol_;
    double points_ = 0;
};

// Only for tests/unit/adaptive_tests.cpp. The compositor draws the shadow of all glass here.
std::shared_ptr<uiui::View> veil(double radius);
class ShadowView final : public uiui::View {
    public:
    static std::shared_ptr<ShadowView> create(double radius);

    protected:
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

    private:
    void updateShadow();
};

enum class Button { Left, Right, Middle };

// UiUi's tracking, activation and pointer interaction around content of our own. Only the content gives way to a press.
class ActionButton final : public uiui::Button {
    public:
    static std::shared_ptr<ActionButton> create();
    std::function<void(bool)> onHover, onPress;
    ui::Button mouseButton = ui::Button::Left;
    uiui::EdgeInsets reach{};

    void add(const std::shared_ptr<uiui::View> &view) const { content_->addSubview(view); }
    void seat(const RectD &frame, double radius) const; // where the pill lies
    void choose(bool chosen, double seconds = 0);

    void pointerInteractionWillEnterRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                           uiui::PointerInteractionAnimator &) override;
    void pointerInteractionWillExitRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                          uiui::PointerInteractionAnimator &) override;
    void touchesBegan(const uiui::Touches &touches, const uiui::Event &event) override;
    bool pointMostlyInside(ipr::Point point, const uiui::Event *event) const override;

    protected:
    void layoutSubviews() override;
    void stateDidChange() override;

    private:
    std::shared_ptr<uiui::View> pill_, content_;
    bool chosen_ = false, down_ = false;
};

// A root view that knows whether the pointer is anywhere on the surface
class RootView final : public uiui::View {
    public:
    static std::shared_ptr<RootView> create();
    std::function<void(bool)> onPointerInside;
    std::function<void(PointD)> onPointerMove;
    std::function<void(Button, PointD)> onBackgroundTap; // where no view took the click
    std::function<void()> onLayout;
    // Moves a point no view covers onto one, for targets that reach to the screen's edge
    std::function<ipr::Point(ipr::Point)> reach;

    std::shared_ptr<uiui::View> hitTest(ipr::Point point) override;
    void touchesBegan(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesEnded(const uiui::Touches &touches, const uiui::Event &event) override;

    protected:
    void layoutSubviews() override;

    private:
    void hoverChanged(uiui::HoverGestureRecognizer &recognizer);
    Button button_ = Button::Left;
};

Button buttonOf(const uiui::Event &event);

// ---- Lifetimes ----

// Signal connections that end with the object
class Connections {
    public:
    ~Connections() { clear(); }
    template <typename... Args, typename Handler> void add(os_services::Signal<Args...> &signal, Handler handler) {
        const int id = signal.connect(std::move(handler));
        undo_.push_back([&signal, id] { signal.disconnect(id); });
    }
    void clear() {
        for (const auto &undo : undo_) {
            undo();
        }
        undo_.clear();
    }

    private:
    std::vector<std::function<void()>> undo_;
};

// Work for after the current event, dropped when its owner is gone by then
class Later {
    public:
    explicit Later(uiui::wayland::EventLoop &loop) : loop_(loop) {}
    void run(std::function<void()> task) {
        loop_.post([alive = std::weak_ptr<bool>(alive_), task = std::move(task)] {
            if (!alive.expired()) {
                task();
            }
        });
    }
    // For callbacks of services and animations
    template <typename Task> auto guard(Task task) {
        return [alive = std::weak_ptr<bool>(alive_), task = std::move(task)](auto &&...args) {
            if (!alive.expired()) {
                task(std::forward<decltype(args)>(args)...);
            }
        };
    }

    private:
    uiui::wayland::EventLoop &loop_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

// A panel over the whole output that takes the keyboard. It holds neither a LinuxHost nor video memory while closed.
class Overlay {
    public:
    Overlay(ShellContext &context, const char *nameSpace);
    ~Overlay();

    const std::shared_ptr<RootView> &root();
    uiui::LinuxHost &host();
    uiui::LinuxHost *hostIfCreated() const { return host_.get(); }
    uint64_t retiredFrames() const { return retiredFrames_; }
    bool hasHost() const { return bool(host_); }
    bool isOpen() const { return open_; }
    const std::string &output() const { return output_; }

    void setAppearance(uiui::UserInterfaceStyle style);
    void setKeyHandler(std::function<bool(const uiui::wayland::KeyInput &)> handler);
    void setTrimAfterEnter(bool trim) { trimAfterEnter_ = trim; }

    // `enter` runs as an animation once the views are where they start from. Fade root(), not the glass:
    // UiUi reads the opacity of compositor glass from its parents and misses the glass view's own.
    void open(const std::string &output, double duration, std::function<void()> enter);
    // Animates out, unmaps, and then runs `after`: Hyprland gives the focus back to the last window when
    // the panel unmaps, so what moves the focus has to come later.
    void close(double duration, std::function<void()> leave, std::function<void()> after = {});
    void closeNow();
    std::function<void()> onWillHide;
    std::function<void()> onHidden;

    private:
    void ensureHost();
    void enterWhenSeen();
    void trimWhenSettled();
    void hide();
    void retire();
    ShellContext &context_;
    const char *nameSpace_;
    Later later_;
    std::string output_;
    std::shared_ptr<RootView> root_;
    std::unique_ptr<uiui::LinuxHost> host_;
    std::vector<std::unique_ptr<uiui::LinuxHost>> retired_; // hidden, and gone after the current event
    std::optional<uiui::UserInterfaceStyle> appearance_;
    std::function<bool(const uiui::wayland::KeyInput &)> keyHandler_;
    bool open_ = false;
    bool trimAfterEnter_ = false;
    int trimTries_ = 0;
    std::function<void()> after_;
    uiui::wayland::Timer hideTimer_, afterTimer_, trimTimer_, enterTimer_;
    std::function<void()> enter_; // until its surface has been seen
    double enterDuration_ = 0;
    int enterLooks_ = 0;
    uint64_t framesBefore_ = 0;
    uint64_t opening_ = 0; // counts them, for what the compositor says late about an earlier one
    uint64_t retiredFrames_ = 0;
};

// The output a panel is on: the named one, else the first
// A new output is announced before its size is, and no surface can be laid out on one without
inline bool isKnown(const uiui::wayland::OutputInfo &output) { return output.size.width > 0 && output.size.height > 0; }
uiui::wayland::OutputInfo outputInfo(const uiui::wayland::WaylandApp &app, const std::string &name);
std::string focusedOutput(const ShellContext &context);
// The icon of the app a window belongs to, or null
std::shared_ptr<const uiui::Image> appPicture(const ShellContext &context, std::string_view windowClass, double points);
inline SizeD sizeOf(const uiui::wayland::OutputInfo &output) {
    return {double(output.size.width), double(output.size.height)};
}

// Lets the host's views see the pointer hover. For every panel, once, before it shows.
void enableHover(uiui::LinuxHost &host);

std::shared_ptr<uiui::ViewController> controllerFor(std::shared_ptr<uiui::View> view);

} // namespace os_shell::bar::ui
