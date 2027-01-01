#include "ui.hpp"
#include "os_shell/glass.hpp"
#include "os_shell/ink.hpp"

#include "UiUi/Animation/Spring.h"
#include "UiUi/Application/Application.h"
#include "UiUi/Application/Window.h"
#include "UiUi/Events/EventDispatcher.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "Vulkan/LayerRenderer.h"

#include <malloc.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace os_shell::bar::ui {

using namespace uiui;

// ---- Motion ----

void easeOut(double seconds, const std::function<void()> &changes, double delay) {
    View::animateSpring(seconds, 0, 2 * std::numbers::pi / seconds, delay, {}, changes);
}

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

bool isFullBleed(const os_services::RgbaImage &image) {
    const auto solid = [&](int x, int y) { return image.pixels[(size_t(y) * size_t(image.width) + size_t(x)) * 4 + 3] >= 128; };
    if (image.width < 1 || image.height < 1 || image.pixels.size() < size_t(image.width) * size_t(image.height) * 4) {
        return false;
    }
    const int middleX = image.width / 2, middleY = image.height / 2;
    return solid(0, middleY) && solid(image.width - 1, middleY) && solid(middleX, 0) && solid(middleX, image.height - 1);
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
Color gray(float light, float lightAlpha, float dark, float darkAlpha) {
    return Color::dynamic([=](const TraitCollection &traits) {
        const bool isDark = traits.userInterfaceStyle == UserInterfaceStyle::Dark;
        return Color::withWhite(isDark ? dark : light).withAlphaComponent(isDark ? darkAlpha : lightAlpha);
    });
}
} // namespace
// First on light glass, then on dark: white and alpha
const Color &ink() { static const Color value = gray(0, .70f, 1, 1); return value; }
const Color &faint() { static const Color value = gray(0, .34f, 1, .45f); return value; }
const Color &mark() { static const Color value = gray(0, .50f, 1, .50f); return value; }
const Color &hairline() { static const Color value = gray(0, .16f, 1, .16f); return value; }
const Color &pill() { static const Color value = gray(1, .70f, 1, .11f); return value; }
const Color &hover() { static const Color value = gray(0, .08f, 1, .06f); return value; }
const Color &pressed() { static const Color value = gray(0, .12f, 1, .09f); return value; }
const Color &inverse() { static const Color value = gray(1, 1, 0, .80f); return value; }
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
    auto view = std::make_shared<InkLabel>();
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

void setRadius(View &view, double radius, bool circle) {
    view.layer()->setCornerRadius(radius);
    view.layer()->setCornerCurve(circle ? ipr::CornerCurve::Circular : ipr::CornerCurve::Continuous);
}

std::shared_ptr<View> plate(double radius, const Color &color, bool circle) {
    auto view = std::make_shared<View>();
    view->setBackgroundColor(color);
    setRadius(*view, radius, circle);
    view->setUserInteractionEnabled(false);
    return view;
}

std::shared_ptr<VisualEffectView> glass(double radius) { return makeShellGlass(radius); }

void lay(VisualEffectView &glass, const std::shared_ptr<View> &view) {
    TraitCollection plain;
    plain.vibrancy = UserInterfaceVibrancy::None;
    plain.userInterfaceRenderingMode = UserInterfaceRenderingMode::Standard;
    view->setTraitOverrides(plain); // the content view's own overrides are the effect's
    glass.contentView()->addSubview(view);
}

void lift(View &view) {
    view.layer()->setShadowColor({0, 0, 0, 1});
    view.layer()->setShadowOpacity(.14f);
    view.layer()->setShadowRadius(3);
    view.layer()->setShadowOffset({0, 1});
}

std::shared_ptr<View> pill(double radius, bool circle) {
    auto view = plate(radius, color::pill(), circle);
    lift(*view);
    return view;
}

std::shared_ptr<Badge> Badge::create() {
    auto view = std::make_shared<Badge>();
    view->setUserInteractionEnabled(false);
    view->setHidden(true);
    view->addSubview(view->plate_ = plate(kHeight / 2, color::ink(), true));
    view->addSubview(view->label_ = label("", 10, FontWeight::Semibold, color::inverse()));
    return view;
}

void Badge::show(const std::string &text, PointD center) {
    const bool hide = text.empty();
    if (isHidden() == hide && label_->text() == text && lastCenter_ == center) {
        return;
    }
    lastCenter_ = center;
    setText(*label_, text);
    if (isHidden() != hide) setHidden(hide);
    if (hide) return;
    const double width = std::max(kHeight, textWidth(*label_) + 7);
    View::performWithoutAnimation([&] {
        place(*this, {snap(center.x - width / 2), snap(center.y - kHeight / 2), width, kHeight});
        place(*plate_, {0, 0, width, kHeight});
        place(*label_, {0, 0, width, kHeight});
    });
}

std::shared_ptr<IconView> IconView::create(const Color &tint) {
    auto view = std::make_shared<IconView>();
    view->setUserInteractionEnabled(false);
    view->image_->setContentGravity(ipr::ContentGravity::ResizeAspect);
    view->image_->setTintColor(tint);
    view->addSubview(view->image_); // a view can only take subviews once a shared_ptr owns it
    return view;
}

std::shared_ptr<IconView> IconView::create(const std::string &symbol, double points, ImageSymbolWeight weight) {
    auto view = create();
    view->setSymbol(symbol, points, weight);
    return view;
}

void IconView::setSymbol(const std::string &name, double points, ImageSymbolWeight weight) {
    if (symbol_ != name || points_ != points) {
        setImage(symbol(name, points, weight));
        symbol_ = name;
        points_ = points;
    }
}

void IconView::setImage(std::shared_ptr<const Image> image) {
    symbol_.clear();
    if (image_->image() != image) {
        image_->setImage(std::move(image));
        shadeInk(*image_);
        setNeedsLayout();
    }
}

void IconView::setTint(const Color &color) {
    if (image_->tintColor() != color) {
        image_->setTintColor(color);
    }
}

void IconView::layoutSubviews() {
    View::layoutSubviews();
    if (const auto &image = image_->image()) {
        const auto room = bounds().size, size = image->size();
        View::performWithoutAnimation([&] {
            place(*image_, {snap((room.width - size.width) / 2), snap((room.height - size.height) / 2), size.width, size.height});
        });
    }
}

std::shared_ptr<View> veil(double radius) {
    return plate(radius, color::pill());
}

std::shared_ptr<ShadowView> ShadowView::create(double radius) {
    auto view = std::make_shared<ShadowView>();
    view->setUserInteractionEnabled(false);
    view->layer()->setShadowPathIsBounds(true);
    view->layer()->setPunchoutShadow(true);
    ui::setRadius(*view, radius);
    view->updateShadow(); // a view only knows its traits once a shared_ptr owns it
    return view;
}

void ShadowView::updateShadow() {
    lift(*this);
    layer()->setShadowOpacity(traitCollection().userInterfaceStyle == UserInterfaceStyle::Dark ? .30f : .14f);
}

void ShadowView::traitCollectionDidChange(const TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    updateShadow();
}

// ---- Input ----

Button buttonOf(const Event &event) {
    const auto mask = static_cast<uint64_t>(event.buttonMask());
    return mask & 2 ? Button::Right : mask & 4 ? Button::Middle : Button::Left;
}

std::shared_ptr<ActionButton> ActionButton::create() {
    auto button = std::make_shared<ActionButton>();
    button->setRequiredButtonMask(EventButtonMask::Primary | EventButtonMask::Secondary | EventButtonMask(4));
    // The pointer interaction tells what is hovered. An effect of its own would move the content along with the pointer.
    button->setPointerStyleProvider([](uiui::Button &, const auto &, const auto &) { return std::optional<PointerStyle>(); });
    button->pill_ = pill(0);
    button->pill_->setAlpha(0);
    button->content_ = std::make_shared<View>();
    button->content_->setUserInteractionEnabled(false);
    button->addSubview(button->pill_);
    button->addSubview(button->content_);
    return button;
}

void ActionButton::seat(const RectD &frame, double radius) const {
    pill_->setFrame(rect(frame));
    setRadius(*pill_, radius, radius >= capsule(frame.width, frame.height));
}

void ActionButton::choose(bool chosen, double seconds) {
    if (std::exchange(chosen_, chosen) == chosen) {
        return;
    }
    const auto change = [this] { pill_->setAlpha(chosen_ ? 1 : 0); };
    if (seconds > 0) {
        View::animate(seconds, 0, AnimationOptions(AnimationCurve::EaseOut), change);
    } else {
        View::performWithoutAnimation(change);
    }
}

void ActionButton::pointerInteractionWillEnterRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &,
                                                      PointerInteractionAnimator &) {
    if (onHover) onHover(true);
}

void ActionButton::pointerInteractionWillExitRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &,
                                                     PointerInteractionAnimator &) {
    if (onHover) onHover(false);
}

void ActionButton::touchesBegan(const Touches &touches, const Event &event) {
    mouseButton = buttonOf(event);
    uiui::Button::touchesBegan(touches, event);
}

bool ActionButton::pointMostlyInside(ipr::Point point, const Event *event) const {
    const auto size = bounds().size;
    // The root projects an edge press into the button. Its release still has the actual pointer location.
    return (point.x >= -reach.left && point.y >= -reach.top && point.x < size.width + reach.right &&
            point.y < size.height + reach.bottom) || uiui::Button::pointMostlyInside(point, event);
}

void ActionButton::layoutSubviews() {
    uiui::Button::layoutSubviews();
    const auto size = bounds().size;
    if (content_->bounds().size != size) {
        content_->setBounds({0, 0, size.width, size.height});
        content_->setCenter({size.width / 2, size.height / 2});
    }
}

void ActionButton::stateDidChange() {
    uiui::Button::stateDidChange();
    const bool now = isHighlighted();
    if (!content_ || std::exchange(down_, now) == now) return;
    if (now) {
        View::performWithoutAnimation([this] { content_->setTransform(ipr::Transform3D::scale(.975, .975)); });
    } else {
        static const double back = Spring::fromSettlingDuration(.16, 1).duration();
        View::animateSpring(back, 0, 0, 0, {}, [this] { content_->setTransform(ipr::Transform3D::identity); });
    }
    if (onPress) onPress(now);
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

namespace {
constexpr int kEnterLooks = 60; // 4 ms apart
}

Overlay::Overlay(ShellContext &context, const char *nameSpace)
    : context_(context), nameSpace_(nameSpace), later_(context.app.loop()),
      hideTimer_(context.app.loop(), [this] { hide(); }), afterTimer_(context.app.loop(), [this] {
          if (const auto after = std::exchange(after_, nullptr)) {
              after();
          }
      }), trimTimer_(context.app.loop(), [this] { trimWhenSettled(); }),
      enterTimer_(context.app.loop(), [this] { enterWhenSeen(); }) {}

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
    host_->setAdaptiveAppearance(true);
    if (keyHandler_) {
        host_->setKeyHandler(keyHandler_);
    }
    // Asked for again by then, it is up once more and stays
    host_->setClosedHandler([this] {
        later_.run([this, opening = opening_] {
            if (opening == opening_) hide();
        });
    });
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

void Overlay::open(const std::string &output, double duration, std::function<void()> enter) {
    // Reopened while it fades out: the last choice still counts
    afterTimer_.stop();
    if (const auto after = std::exchange(after_, nullptr)) {
        after();
    }
    const bool up = open_ || hideTimer_.isActive();
    hideTimer_.stop();
    trimTimer_.stop();
    open_ = true;
    ++opening_;
    const bool outputChanged = output != output_;
    output_ = output;
    const bool freshHost = !host_;
    ensureHost();
    if (outputChanged && !freshHost) {
        auto config = host_->surface().layerConfig();
        config.output = output_;
        host_->surface().setLayerConfig(std::move(config));
    }
    enter_ = std::move(enter);
    enterDuration_ = duration;
    trimTries_ = 0;
    enterLooks_ = up ? kEnterLooks : 0;
    framesBefore_ = host_->surface().stats().presents;
    host_->show();
    enterWhenSeen();
}

// An ease-out has most of its way behind it after a few frames, and a surface that has only just been asked for may take
// longer than that to come up: what it brings in would pop. So it starts once the first frame has been handed over,
// or without one after a quarter of a second.
void Overlay::enterWhenSeen() {
    if (!host_ || !enter_) {
        return;
    }
    if (host_->surface().stats().presents == framesBefore_ && enterLooks_++ < kEnterLooks) {
        enterTimer_.start(std::chrono::milliseconds(4));
        return;
    }
    easeOut(enterDuration_, std::exchange(enter_, nullptr));
    if (trimAfterEnter_) {
        trimTimer_.start(std::chrono::microseconds(int64_t(enterDuration_ * 1e6)) + std::chrono::milliseconds(80));
    }
}

void Overlay::trimWhenSettled() {
    if (!open_ || !host_) {
        return;
    }
    if (host_->windowScene()->hasPendingUpdates() || !host_->surface().isMapped()) {
        // While the output is off nothing settles, and asking again and again would only keep the machine awake
        if (trimTries_++ < 50) trimTimer_.start(std::chrono::milliseconds(80));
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
    enterTimer_.stop();
    enter_ = nullptr;
    after_ = std::move(after);
    easeOut(duration, leave);
    // A timer and not the animation's end, which never comes while the output is off
    hideTimer_.start(std::chrono::microseconds(int64_t(duration * 1e6)) + std::chrono::milliseconds(20));
}

void Overlay::closeNow() {
    open_ = false;
    after_ = nullptr;
    trimTimer_.stop();
    enterTimer_.stop();
    afterTimer_.stop();
    if (!host_ && !hideTimer_.isActive()) {
        return;
    }
    hide();
}

void Overlay::hide() {
    hideTimer_.stop();
    trimTimer_.stop();
    enterTimer_.stop();
    enter_ = nullptr;
    open_ = false;
    if (onWillHide) {
        onWillHide();
    }
    if (open_) {
        return; // opened again from there
    }
    retire();
    if (onHidden) {
        onHidden();
    }
    if (after_) {
        afterTimer_.start(std::chrono::milliseconds(20));
    }
}

// Releases the Vulkan renderer, its pipelines and the window. root_ stays for the next time. Off the screen at once, but
// destroyed only after the current event: that may be a key or a click the host is still in the middle of handing out.
void Overlay::retire() {
    if (!host_) {
        return;
    }
    host_->hide();
    retiredFrames_ += host_->surface().stats().presents;
    // A view belongs to one controller, and root_ may be wanted in the next host before this one is gone
    const auto controller = host_->contentWindow()->rootViewController();
    host_->contentWindow()->setRootViewController(nullptr);
    if (controller) {
        controller->setView(nullptr);
    }
    retired_.push_back(std::move(host_));
    later_.run([this] {
        retired_.clear();
        ::malloc_trim(0);
    });
}

wayland::OutputInfo outputInfo(const wayland::WaylandApp &app, const std::string &name) {
    auto outputs = app.outputs();
    std::erase_if(outputs, [](const auto &output) { return !isKnown(output); });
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
