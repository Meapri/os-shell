#include "ui.hpp"

#include "Scene/ImageContent.h"
#include "UiUi/Application/Application.h"
#include "UiUi/Application/Window.h"
#include "UiUi/Events/EventDispatcher.h"
#include "Vulkan/LayerRenderer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace os_shell::bar::ui {

using namespace uiui;

// ---- Images ----

namespace {
class RgbaSource final : public ipr::ImageSource {
    public:
    explicit RgbaSource(os_services::ImagePtr image) : image_(std::move(image)) {}

    ipr::Size pixelSize() const override { return {double(image_->width), double(image_->height)}; }

    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        const auto columns = std::min(width, size_t(std::lround(contentSize.width)));
        const auto rows = std::min(height, size_t(std::lround(contentSize.height)));
        if (columns == 0 || rows == 0) {
            return false;
        }
        pixels.assign(width * height * 4, 0);
        const bool exact = columns == size_t(image_->width) && rows == size_t(image_->height);
        for (size_t y = 0; y < rows; ++y) {
            uint8_t *out = &pixels[y * width * 4];
            for (size_t x = 0; x < columns; ++x, out += 4) {
                exact ? copy(int(x), int(y), out)
                      : sample((double(x) + 0.5) * image_->width / double(columns) - 0.5,
                               (double(y) + 0.5) * image_->height / double(rows) - 0.5, out);
            }
        }
        return true;
    }

    private:
    // One pixel as premultiplied BGRA
    void copy(int x, int y, uint8_t *out) const {
        const uint8_t *in = &image_->pixels[(size_t(y) * size_t(image_->width) + size_t(x)) * 4];
        const unsigned alpha = in[3];
        const auto channel = [&](int index) {
            return image_->premultiplied ? in[index] : uint8_t((in[index] * alpha + 127) / 255);
        };
        out[0] = channel(2);
        out[1] = channel(1);
        out[2] = channel(0);
        out[3] = uint8_t(alpha);
    }

    void sample(double x, double y, uint8_t *out) const {
        x = std::clamp(x, 0.0, double(image_->width - 1));
        y = std::clamp(y, 0.0, double(image_->height - 1));
        const int left = int(x), top = int(y);
        const int right = std::min(left + 1, image_->width - 1), bottom = std::min(top + 1, image_->height - 1);
        uint8_t corner[4][4];
        copy(left, top, corner[0]);
        copy(right, top, corner[1]);
        copy(left, bottom, corner[2]);
        copy(right, bottom, corner[3]);
        const double u = x - left, v = y - top;
        for (int index = 0; index < 4; ++index) {
            const double above = corner[0][index] * (1 - u) + corner[1][index] * u;
            const double below = corner[2][index] * (1 - u) + corner[3][index] * u;
            out[index] = uint8_t(std::lround(above * (1 - v) + below * v));
        }
    }

    os_services::ImagePtr image_;
};
} // namespace

std::shared_ptr<const Image> toImage(const os_services::ImagePtr &image, double scale) {
    if (!image || image->width <= 0 || image->height <= 0 ||
        image->pixels.size() < size_t(image->width) * size_t(image->height) * 4) {
        return nullptr;
    }
    return Image::fromSource(std::make_shared<RgbaSource>(image), scale);
}

bool isMonochrome(const os_services::RgbaImage &image) {
    int low = 255, high = 0;
    bool any = false;
    for (size_t index = 0; index + 3 < image.pixels.size(); index += 4) {
        const uint8_t *pixel = &image.pixels[index];
        const int alpha = pixel[3];
        if (alpha < 128) {
            continue; // the edges say little about the color
        }
        any = true;
        for (int channel = 0; channel < 3; ++channel) {
            const int value = image.premultiplied ? std::min(255, pixel[channel] * 255 / alpha) : pixel[channel];
            low = std::min(low, value);
            high = std::max(high, value);
        }
    }
    return any && high - low <= 28;
}

std::shared_ptr<const Image> toGlyph(const os_services::ImagePtr &image, double scale) {
    auto picture = toImage(image, scale);
    return picture && isMonochrome(*image) ? picture->withRenderingMode(ImageRenderingMode::AlwaysTemplate) : picture;
}

bool rasterizeForTest(
    const os_services::ImagePtr &image, size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels
) {
    return RgbaSource(image).rasterize(width, height, contentSize, pixels);
}

std::shared_ptr<const Image> symbol(const std::string &name, double points, ImageSymbolWeight weight) {
    auto configuration = ImageSymbolConfiguration::withPointSize(points, weight);
    configuration.displayScale = displayScale();
    return Image::systemNamed(name, configuration);
}

// ---- Colors ----

namespace color {
namespace {
bool isLight(const TraitCollection &traits) {
    return traits.userInterfaceStyle != UserInterfaceStyle::Dark;
}
Color dynamic(Color (*pick)(bool)) {
    return Color::dynamic([pick](const TraitCollection &traits) { return pick(isLight(traits)); });
}
} // namespace
#define OS_SHELL_BAR_COLOR(name, expression)                                                                 \
    const Color &name() {                                                                                    \
        static const Color value = dynamic(expression);                                                      \
        return value;                                                                                        \
    }
OS_SHELL_BAR_COLOR(ink, &ShellPalette::inkPrimary)
OS_SHELL_BAR_COLOR(secondary, &ShellPalette::inkSecondary)
OS_SHELL_BAR_COLOR(muted, &ShellPalette::inkMuted)
OS_SHELL_BAR_COLOR(subtle, &ShellPalette::surfaceSubtle)
OS_SHELL_BAR_COLOR(hover, &ShellPalette::surfaceHover)
OS_SHELL_BAR_COLOR(pressed, [](bool light) { return light ? Color(0, 0, 0, 0.14f) : Color(1, 1, 1, 0.20f); })
OS_SHELL_BAR_COLOR(hairline, &ShellPalette::hairline)
OS_SHELL_BAR_COLOR(accent, &ShellPalette::accent)
OS_SHELL_BAR_COLOR(green, &ShellPalette::green)
OS_SHELL_BAR_COLOR(red, &ShellPalette::red)
// The clear end of a fade has the other end's hue, or the fade passes through gray
OS_SHELL_BAR_COLOR(clear, [](bool light) { return light ? Color(0, 0, 0, 0) : Color(1, 1, 1, 0); })
OS_SHELL_BAR_COLOR(floating, [](bool light) { return light ? Color(0.98f, 0.98f, 0.99f, 0.88f) : Color(0.11f, 0.11f, 0.12f, 0.82f); })
OS_SHELL_BAR_COLOR(sheetVeil, [](bool light) { return light ? Color(1, 1, 1, 0.00f) : Color(0.04f, 0.04f, 0.05f, 0.15f); })
OS_SHELL_BAR_COLOR(sheetWell, [](bool light) { return light ? ShellPalette::surfaceSubtle(true) : Color(0, 0, 0, 0.16f); })
OS_SHELL_BAR_COLOR(sheetSecondary, [](bool light) { return light ? ShellPalette::inkSecondary(true) : Color(0xec / 255.0f, 0xec / 255.0f, 0xef / 255.0f); })
OS_SHELL_BAR_COLOR(sheetMuted, [](bool light) { return light ? Color(0x3f / 255.0f, 0x3f / 255.0f, 0x46 / 255.0f) : Color(0xd0 / 255.0f, 0xd0 / 255.0f, 0xd6 / 255.0f); })
#undef OS_SHELL_BAR_COLOR
const Color &onAccent() {
    static const Color value = Color::white();
    return value;
}
} // namespace color

double displayScale() {
    const auto scale = Application::baseFallbackTraitCollection().displayScale;
    return scale > 0 ? double(scale) : 1;
}

double snap(double value) {
    const double scale = displayScale();
    return std::round(value * scale) / scale;
}

double snapUp(double value) {
    const double scale = displayScale();
    return std::ceil(value * scale - 1e-6) / scale;
}

// ---- Views ----

std::shared_ptr<Label> label(
    const std::string &text, double points, FontWeight weight, const Color &color, TextAlignment alignment
) {
    auto view = std::make_shared<Label>();
    view->setText(text);
    view->setFont(Font::systemFont(points, weight));
    view->setTextColor(color);
    view->setTextAlignment(alignment);
    view->setUserInteractionEnabled(false);
    return view;
}

void setText(Label &label, const std::string &text) {
    if (label.text() != text) {
        label.setText(text);
    }
}

double textWidth(const Label &label) {
    return label.text().empty() ? 0 : snapUp(label.intrinsicContentSize().width);
}

void place(View &view, const RectD &frame) {
    const auto size = view.bounds().size;
    const auto center = view.center();
    if (size.width != frame.width || size.height != frame.height) {
        view.setBounds({0, 0, frame.width, frame.height});
    }
    const ipr::Point wanted{frame.x + frame.width / 2, frame.y + frame.height / 2};
    if (center.x != wanted.x || center.y != wanted.y) {
        view.setCenter(wanted);
    }
}

void setRadius(View &view, double radius) {
    view.layer()->setCornerRadius(radius);
    view.layer()->setCornerCurve(ipr::CornerCurve::Continuous);
}

std::shared_ptr<View> plate(double radius, const Color &color) {
    auto view = std::make_shared<View>();
    view->setBackgroundColor(color);
    setRadius(*view, radius);
    view->setUserInteractionEnabled(false);
    return view;
}

std::shared_ptr<VisualEffectView> glass(double radius, bool circle, GlassEffectStyle style) {
    auto view = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(style));
    view->setCornerRadius(radius, !circle);
    return view;
}

IconView::IconView() : image_(std::make_shared<ImageView>()) {
    setUserInteractionEnabled(false);
    image_->setTintColor(color::ink());
}

std::shared_ptr<IconView> IconView::create() {
    auto view = std::make_shared<IconView>();
    view->addSubview(view->image_); // a view can only take subviews once a shared_ptr owns it
    return view;
}

void IconView::setSymbol(const std::string &name, double points, ImageSymbolWeight weight) {
    if (symbol_ == name && points_ == points && !picture_) {
        return;
    }
    symbol_ = name;
    points_ = points;
    picture_ = false;
    image_->setContentGravity(ipr::ContentGravity::Center);
    image_->setImage(symbol(name, points, weight));
    setNeedsLayout();
}

void IconView::setPicture(std::shared_ptr<const Image> image) {
    picture_ = true;
    symbol_.clear();
    image_->setContentGravity(ipr::ContentGravity::ResizeAspect);
    image_->setImage(std::move(image));
    setNeedsLayout();
}

void IconView::setTint(const Color &color) {
    image_->setTintColor(color);
}

void IconView::layoutSubviews() {
    View::layoutSubviews();
    const auto size = bounds().size;
    if (picture_ || !image_->image()) {
        image_->setFrame({0, 0, size.width, size.height});
        return;
    }
    const auto drawn = image_->image()->size();
    image_->setFrame({snap((size.width - drawn.width) / 2), snap((size.height - drawn.height) / 2), drawn.width, drawn.height});
}

OutlineView::OutlineView(double radius, double width) : radius_(radius), width_(width) {
    setUserInteractionEnabled(false);
    shape_->setFills(false);
    shape_->setStroke(ipr::path::StrokeStyle{.width = width});
    layer()->addSublayer(shape_);
}

void OutlineView::setColor(const Color &color) {
    color_ = color;
    shape_->setStrokeColor(color.components(traitCollection()));
}

void OutlineView::traitCollectionDidChange(const TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    shape_->setStrokeColor(color_.components(traitCollection()));
}

void OutlineView::layoutSubviews() {
    View::layoutSubviews();
    const auto size = bounds().size;
    if (shape_->bounds().size == size) {
        return;
    }
    shape_->setFrame({0, 0, size.width, size.height});
    const double inset = width_ / 2;
    shape_->setPath(ipr::Path::roundedRectangle(
                        {inset, inset, std::max(0.0, size.width - width_), std::max(0.0, size.height - width_)},
                        std::max(0.0, radius_ - inset)
    ).data());
}

// ---- Input ----

Button buttonOf(const Event &event) {
    const auto mask = static_cast<uint64_t>(event.buttonMask());
    return mask & 2 ? Button::Right : mask & 4 ? Button::Middle : Button::Left;
}

namespace {
bool isInside(const View &view, const Touches &touches) {
    if (touches.empty()) {
        return false;
    }
    const auto self = std::const_pointer_cast<View>(view.shared_from_this());
    const auto at = touches.front()->locationInView(self);
    const auto size = view.bounds().size;
    // Lenient, because targets on the bar reach past it to the edge of the screen
    constexpr double kSlop = 14;
    return at && at->x >= -kSlop && at->y >= -kSlop && at->x <= size.width + kSlop && at->y <= size.height + kSlop;
}
} // namespace

Pressable::Pressable(double radius)
    : backing_(plate(radius, color::clear())), content_(std::make_shared<View>()), resting_(color::clear()),
      hover_(color::hover()) {
    content_->setUserInteractionEnabled(false);
}

void Pressable::attach() {
    insertSubview(backing_, 0);
    insertSubview(content_, 1);
    const auto self = std::static_pointer_cast<Pressable>(shared_from_this());
    auto hover = std::make_shared<HoverGestureRecognizer>();
    hover->addTarget(self, &Pressable::hoverChanged);
    addGestureRecognizer(hover);
    auto wheel = std::make_shared<PanGestureRecognizer>();
    wheel->setAllowedScrollTypesMask(ScrollTypeMask::All);
    // The wheel only: a press is the view's own
    wheel->setShouldReceive([](const PointerEvent &) { return false; });
    wheel->setShouldBegin([weak = std::weak_ptr<Pressable>(self)] {
        const auto view = weak.lock();
        return view && view->onScroll;
    });
    wheel->addTarget(self, &Pressable::scrolled);
    addGestureRecognizer(wheel);
}

void Pressable::setBackingFrame(std::optional<ipr::Rect> frame) {
    if (backingFrame_ != frame) {
        backingFrame_ = frame;
        setNeedsLayout();
    }
}

void Pressable::setResting(const Color &color) {
    if (!(resting_ == color)) {
        resting_ = color;
        updateColor(false);
    }
}

void Pressable::setHoverColor(const Color &color) {
    hover_ = color;
}

void Pressable::setEngaged(bool engaged) {
    if (std::exchange(engaged_, engaged) != engaged) {
        updateColor(true);
    }
}

void Pressable::setEnabled(bool enabled) {
    if (std::exchange(enabled_, enabled) != enabled) {
        setAlpha(enabled ? 1 : 0.4);
        updateColor(false);
    }
}

void Pressable::layoutSubviews() {
    View::layoutSubviews();
    const auto size = bounds().size;
    const auto lit = backingFrame_.value_or(ipr::Rect{0, 0, size.width, size.height});
    // By bounds and center: a view that is scaled, as while it is pressed, refuses a frame
    place(*backing_, {lit.origin.x, lit.origin.y, lit.size.width, lit.size.height});
    place(*content_, {0, 0, size.width, size.height});
}

void Pressable::hoverChanged(HoverGestureRecognizer &recognizer) {
    const auto state = recognizer.state();
    const bool inside = state == GestureState::Began || state == GestureState::Changed;
    if (std::exchange(hovered_, inside) == inside) {
        return;
    }
    updateColor(true);
    appearanceDidChange();
    if (onHover) {
        onHover(inside);
    }
}

void Pressable::scrolled(PanGestureRecognizer &recognizer) {
    // LinuxHost moves content three lines for one notch of a wheel
    constexpr double kNotch = 52.5;
    const auto state = recognizer.state();
    const auto moved = recognizer.translationInView(shared_from_this());
    if (!moved || state == GestureState::Cancelled || state == GestureState::Failed) {
        scrolled_ = 0;
        return;
    }
    const double total = std::abs(moved->y) >= std::abs(moved->x) ? moved->y : moved->x;
    const int steps = int(std::trunc((total - scrolled_) / kNotch * 1.001));
    if (steps != 0 && onScroll) {
        scrolled_ += steps * kNotch;
        onScroll(steps);
    }
    if (state == GestureState::Ended) {
        scrolled_ = 0;
    }
}

void Pressable::setPressed(bool pressed) {
    if (std::exchange(pressed_, pressed) == pressed) {
        return;
    }
    updateColor(true);
    const auto scale = [this](double factor) {
        const auto transform = factor == 1 ? ipr::Transform3D::identity : ipr::Transform3D::scale(factor, factor);
        content_->setTransform(transform);
        backing_->setTransform(transform);
    };
    if (pressed) {
        View::animate(0.09, [&] { scale(0.92); });
    } else {
        View::animateSpring(0.26, 0.35, 0, 0, {}, [&] { scale(1); });
    }
    if (onPress) {
        onPress(pressed);
    }
}

void Pressable::updateColor(bool animated) {
    const Color &next = !enabled_   ? resting_
                        : pressed_  ? color::pressed()
                        : hovered_  ? hover_
                        : engaged_  ? color::hover()
                                    : resting_;
    if (backing_->backgroundColor() == next) {
        return;
    }
    if (animated) {
        View::animate(0.11, [&] { backing_->setBackgroundColor(next); });
    } else {
        View::performWithoutAnimation([&] { backing_->setBackgroundColor(next); });
    }
}

void Pressable::touchesBegan(const Touches &, const Event &event) {
    if (!enabled_) {
        return;
    }
    button_ = buttonOf(event);
    tracking_ = true;
    setPressed(true);
}

void Pressable::touchesMoved(const Touches &touches, const Event &) {
    if (tracking_) {
        setPressed(isInside(*this, touches));
    }
}

void Pressable::touchesEnded(const Touches &touches, const Event &) {
    if (!std::exchange(tracking_, false)) {
        return;
    }
    setPressed(false);
    if (isInside(*this, touches) && onTap) {
        const auto tap = onTap; // it may replace the view
        tap(button_);
    }
}

void Pressable::touchesCancelled(const Touches &, const Event &) {
    tracking_ = false;
    setPressed(false);
}

std::shared_ptr<RootView> RootView::create() {
    auto view = std::make_shared<RootView>();
    auto hover = std::make_shared<HoverGestureRecognizer>();
    hover->addTarget(view, &RootView::hoverChanged);
    view->addGestureRecognizer(hover);
    return view;
}

std::shared_ptr<View> RootView::hitTest(ipr::Point point) {
    return View::hitTest(reach ? reach(point) : point);
}

void RootView::touchesBegan(const Touches &, const Event &event) {
    button_ = buttonOf(event);
}

void RootView::touchesEnded(const Touches &touches, const Event &) {
    if (touches.empty() || !onBackgroundTap) {
        return;
    }
    if (const auto at = touches.front()->locationInView(shared_from_this())) {
        onBackgroundTap(button_, {at->x, at->y});
    }
}

void RootView::hoverChanged(HoverGestureRecognizer &recognizer) {
    const auto state = recognizer.state();
    const bool inside = state == GestureState::Began || state == GestureState::Changed;
    if (state != GestureState::Changed && onPointerInside) {
        onPointerInside(inside);
    }
    if (inside && onPointerMove) {
        if (const auto at = recognizer.locationInView(shared_from_this())) {
            onPointerMove({at->x, at->y});
        }
    }
}

void RootView::layoutSubviews() {
    View::layoutSubviews();
    if (onLayout) {
        onLayout();
    }
}

// ---- Panels ----

Overlay::Overlay(ShellContext &context, const char *nameSpace)
    : context_(context), nameSpace_(nameSpace), later_(context.app.loop()),
      hideTimer_(context.app.loop(), [this] { hide(); }), afterTimer_(context.app.loop(), [this] {
          if (const auto after = std::exchange(after_, nullptr)) {
              after();
          }
      }), trimTimer_(context.app.loop(), [this] { trimWhenSettled(); }) {}

Overlay::~Overlay() = default;

const std::shared_ptr<RootView> &Overlay::root() {
    if (!root_) {
        root_ = RootView::create();
    }
    return root_;
}

void Overlay::ensureHost() {
    if (host_) {
        return;
    }
    const auto rootView = root();
    host_ = LinuxHost::createPanel(
        context_.app,
        {.nameSpace = nameSpace_,
         .output = output_,
         .layer = wayland::Layer::Overlay,
         .anchors = wayland::AnchorTop | wayland::AnchorBottom | wayland::AnchorLeft | wayland::AnchorRight,
         .size = {},
         .exclusiveZone = -1,
         .margins = {},
         .keyboard = wayland::KeyboardInteractivity::Exclusive},
        context_.makeBackend(),
        [rootView] { return controllerFor(rootView); }
    );
    enableHover(*host_);
    host_->setAppearance(appearance_.value_or(context_.uiStyle()));
    if (keyHandler_) {
        host_->setKeyHandler(keyHandler_);
    }
    std::erase_if(glassProfiles_, [this](const auto &entry) {
        const auto view = entry.first.lock();
        if (!view) {
            return true;
        }
        host_->setGlassProfile(view, entry.second);
        return false;
    });
    host_->setClosedHandler([this] { later_.run([this] { hide(); }); });
}

LinuxHost &Overlay::host() {
    ensureHost();
    return *host_;
}

void Overlay::setAppearance(UserInterfaceStyle style) {
    appearance_ = style;
    if (host_) {
        host_->setAppearance(style);
    }
}

void Overlay::setKeyHandler(std::function<bool(const wayland::KeyInput &)> handler) {
    keyHandler_ = std::move(handler);
    if (host_) {
        host_->setKeyHandler(keyHandler_);
    }
}

void Overlay::setGlassProfile(std::weak_ptr<VisualEffectView> view, wayland::GlassProfile profile) {
    const auto locked = view.lock();
    if (!locked) {
        return;
    }
    for (auto &entry : glassProfiles_) {
        if (entry.first.lock() == locked) {
            entry.second = profile;
            if (host_) {
                host_->setGlassProfile(locked, profile);
            }
            return;
        }
    }
    glassProfiles_.emplace_back(std::move(view), profile);
    if (host_) {
        host_->setGlassProfile(locked, profile);
    }
}

void Overlay::open(const std::string &output, double duration, std::function<void()> enter) {
    // Reopened while it fades out: the last choice still counts
    afterTimer_.stop();
    if (const auto after = std::exchange(after_, nullptr)) {
        after();
    }
    hideTimer_.stop();
    trimTimer_.stop();
    open_ = true;
    const bool outputChanged = output != output_;
    output_ = output;
    const bool freshHost = !host_;
    ensureHost();
    if (outputChanged && !freshHost) {
        auto config = host_->surface().layerConfig();
        config.output = output_;
        host_->surface().setLayerConfig(std::move(config));
    }
    host_->show();
    View::animate(duration, 0, AnimationOptions(AnimationCurve::EaseOut), enter);
    if (trimAfterEnter_) {
        trimTimer_.start(std::chrono::microseconds(int64_t(duration * 1e6)) + std::chrono::milliseconds(80));
    }
}

void Overlay::trimWhenSettled() {
    if (!open_ || !host_) {
        return;
    }
    if (host_->windowScene()->hasPendingUpdates() || !host_->surface().isMapped()) {
        trimTimer_.start(std::chrono::milliseconds(80));
        return;
    }
    if (auto *backend = dynamic_cast<wayland::IprVulkanSurfaceBackend *>(&host_->surface().output())) {
        backend->vulkanRenderer().releaseTransientResources();
    }
}

void Overlay::close(double duration, std::function<void()> leave, std::function<void()> after) {
    if (!open_) {
        return;
    }
    open_ = false;
    trimTimer_.stop();
    after_ = std::move(after);
    View::animate(duration, 0, AnimationOptions(AnimationCurve::EaseIn), leave);
    // A timer and not the animation's end, which never comes while the output is off
    hideTimer_.start(std::chrono::microseconds(int64_t(duration * 1e6)) + std::chrono::milliseconds(20));
}

void Overlay::closeNow() {
    open_ = false;
    after_ = nullptr;
    trimTimer_.stop();
    afterTimer_.stop();
    if (!host_ && !hideTimer_.isActive()) {
        return;
    }
    hide();
}

void Overlay::hide() {
    hideTimer_.stop();
    trimTimer_.stop();
    open_ = false;
    if (onWillHide) {
        onWillHide();
    }
    if (host_) {
        host_->hide();
    }
    if (onHidden) {
        onHidden();
    }
    if (after_) {
        afterTimer_.start(std::chrono::milliseconds(20));
    }
}

wayland::OutputInfo outputInfo(const wayland::WaylandApp &app, const std::string &name) {
    const auto outputs = app.outputs();
    const auto found = std::ranges::find(outputs, name, &wayland::OutputInfo::name);
    if (found != outputs.end()) {
        return *found;
    }
    if (!outputs.empty()) {
        return outputs.front();
    }
    wayland::OutputInfo none;
    none.size = {1280, 800};
    return none;
}

std::string focusedOutput(const ShellContext &context) {
    if (context.services.hypr) {
        for (const auto &monitor : context.services.hypr->monitors()) {
            if (monitor.focused) {
                return monitor.name;
            }
        }
    }
    return {};
}

std::shared_ptr<const Image> appPicture(const ShellContext &context, std::string_view windowClass, double points) {
    auto *apps = context.services.apps;
    const auto *app = apps ? apps->forWindowClass(windowClass) : nullptr;
    return app ? toImage(apps->icon(*app, int(std::lround(points * displayScale()))), displayScale()) : nullptr;
}

// WindowScene::dispatchHover drops hovering unless UiUi draws the pointer, which the Linux host leaves to
// the compositor. Turned on for the scene alone, hovering arrives and the system's cursor stays; the
// pointer UiUi would draw besides it is made now and hidden for good.
void enableHover(LinuxHost &host) {
    host.windowScene()->setDrawsPointer(true);
    const auto &window = host.contentWindow();
    HoverFrame frame;
    frame.location = {-1, -1};
    window->eventDispatcher()->dispatchHover(frame);
    for (const auto &view : window->subviews()) {
        if (view->layer()->name() == "DrawnPointerView") {
            view->setHidden(true);
        }
    }
    frame.exited = true;
    window->eventDispatcher()->dispatchHover(frame);
}

std::shared_ptr<ViewController> controllerFor(std::shared_ptr<View> view) {
    auto controller = std::make_shared<ViewController>();
    controller->setView(std::move(view));
    return controller;
}

} // namespace os_shell::bar::ui
