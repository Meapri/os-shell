// The small set of views the bar's panels are built from. Private to the library.
#pragma once

#include "Path/Path.h"
#include "Scene/ShapeLayer.h"
#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Gestures/PanGestureRecognizer/PanGestureRecognizer.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "os_shell/bar/bar_model.hpp"
#include "os_shell/shell_context.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace os_shell::bar::ui {

// ---- Images ----

// The services' RGBA pictures as UiUi images. Null for null.
std::shared_ptr<const uiui::Image> toImage(const os_services::ImagePtr &image, double scale);
// The same for small icons of other programs: one drawn in a single gray takes the view's tint, so that
// neither a white tray icon on light glass nor a dark one on dark glass gets lost.
std::shared_ptr<const uiui::Image> toGlyph(const os_services::ImagePtr &image, double scale);
bool isMonochrome(const os_services::RgbaImage &image);
bool rasterizeForTest(
    const os_services::ImagePtr &image, size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels
);
std::shared_ptr<const uiui::Image> symbol(
    const std::string &name, double points, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium
);

// ---- Colors ----

// ShellPalette in the view's own appearance. One object per color, so setting it twice changes nothing.
namespace color {
const uiui::Color &ink();
const uiui::Color &secondary();
const uiui::Color &muted();
// For the overview, a sheet of Regular glass: the veil below its content and the inks for it, as src/menus has them
const uiui::Color &sheetVeil();
const uiui::Color &sheetWell(); // below what may lie on another fill
const uiui::Color &sheetSecondary();
const uiui::Color &sheetMuted();
const uiui::Color &subtle();
const uiui::Color &hover();
const uiui::Color &pressed();
const uiui::Color &hairline();
const uiui::Color &accent();
const uiui::Color &onAccent();
const uiui::Color &green();
const uiui::Color &red();
const uiui::Color &clear();
const uiui::Color &floating(); // under controls that lie on a picture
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
std::shared_ptr<uiui::View> plate(double radius, const uiui::Color &color);
void setRadius(uiui::View &view, double radius);

std::shared_ptr<uiui::VisualEffectView> glass(
    double radius, bool circle = false, uiui::GlassEffectStyle style = uiui::GlassEffectStyle::Clear
);

// An image centered in its bounds at its own size, on whole pixels
class IconView final : public uiui::View {
    public:
    static std::shared_ptr<IconView> create();
    IconView(); // use create()
    void setSymbol(const std::string &name, double points, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);
    // Stretched to the bounds
    void setPicture(std::shared_ptr<const uiui::Image> image);
    void setTint(const uiui::Color &color);
    bool hasImage() const { return bool(image_->image()); }
    double imageWidth() const { return image_->image() ? image_->image()->size().width : 0; }

    protected:
    void layoutSubviews() override;

    private:
    std::shared_ptr<uiui::ImageView> image_;
    std::string symbol_;
    double points_ = 0;
    bool picture_ = false;
};

// The outline of a rounded rectangle, drawn inside its bounds
class OutlineView final : public uiui::View {
    public:
    OutlineView(double radius, double width);
    void setColor(const uiui::Color &color);

    protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

    private:
    std::shared_ptr<ipr::ShapeLayer> shape_ = std::make_shared<ipr::ShapeLayer>();
    uiui::Color color_;
    double radius_, width_;
};

enum class Button { Left, Right, Middle };

// Something to click: lights up under the pointer and gives way when pressed. What it shows goes into
// content(), which scales with it.
class Pressable : public uiui::View {
    public:
    template <typename T = Pressable, typename... Args> static std::shared_ptr<T> create(Args &&...args) {
        auto view = std::make_shared<T>(std::forward<Args>(args)...);
        view->attach();
        return view;
    }
    explicit Pressable(double radius = 9);

    std::function<void(Button)> onTap;
    std::function<void(bool)> onHover;
    std::function<void(bool)> onPress;
    // Wheel notches or their equivalent on a trackpad; positive is up
    std::function<void(int)> onScroll;

    const std::shared_ptr<uiui::View> &content() const { return content_; }
    // The lit area; the whole view unless set
    void setBackingFrame(std::optional<ipr::Rect> frame);
    void setResting(const uiui::Color &color); // under the content while nothing happens
    void setHoverColor(const uiui::Color &color);
    void setEngaged(bool engaged); // stays lit, for an open panel or the focused app
    void setEnabled(bool enabled);
    bool hovered() const { return hovered_; }
    bool isPressed() const { return pressed_; }
    // Text for the tooltip
    std::string tip;

    void touchesBegan(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesMoved(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesEnded(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesCancelled(const uiui::Touches &touches, const uiui::Event &event) override;

    void attach();

    protected:
    void layoutSubviews() override;
    virtual void appearanceDidChange() {}

    private:
    void hoverChanged(uiui::HoverGestureRecognizer &recognizer);
    void scrolled(uiui::PanGestureRecognizer &recognizer);
    void setPressed(bool pressed);
    void updateColor(bool animated);

    std::shared_ptr<uiui::View> backing_;
    std::shared_ptr<uiui::View> content_;
    std::optional<ipr::Rect> backingFrame_;
    uiui::Color resting_, hover_;
    Button button_ = Button::Left;
    bool hovered_ = false, pressed_ = false, tracking_ = false, engaged_ = false, enabled_ = true;
    double scrolled_ = 0;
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
    bool hasHost() const { return bool(host_); }
    bool isOpen() const { return open_; }
    const std::string &output() const { return output_; }

    void setAppearance(uiui::UserInterfaceStyle style);
    void setKeyHandler(std::function<bool(const uiui::wayland::KeyInput &)> handler);
    void setGlassProfile(std::weak_ptr<uiui::VisualEffectView> view, uiui::wayland::GlassProfile profile);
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
    void trimWhenSettled();
    void hide();
    ShellContext &context_;
    const char *nameSpace_;
    Later later_;
    std::string output_;
    std::shared_ptr<RootView> root_;
    std::unique_ptr<uiui::LinuxHost> host_;
    std::optional<uiui::UserInterfaceStyle> appearance_;
    std::function<bool(const uiui::wayland::KeyInput &)> keyHandler_;
    std::vector<std::pair<std::weak_ptr<uiui::VisualEffectView>, uiui::wayland::GlassProfile>> glassProfiles_;
    bool open_ = false;
    bool trimAfterEnter_ = false;
    std::function<void()> after_;
    uiui::wayland::Timer hideTimer_, afterTimer_, trimTimer_;
};

// The output a panel is on: the named one, else the first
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
