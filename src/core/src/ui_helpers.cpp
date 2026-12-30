#include "os_shell/core/ui_helpers.hpp"

#include "Path/Path.h"
#include "Scene/ImageContent.h"
#include "Scene/ShapeLayer.h"
#include "UiUi/Animation/Spring.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Views/Button/Button.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace os_shell::core {

uiui::Color support(bool light);

namespace {

using uiui::Color;
using uiui::ControlEvent;
using uiui::EventButtonMask;
using uiui::FontWeight;

Color rgb(unsigned hex, float alpha = 1) {
    return {float((hex >> 16) & 255) / 255, float((hex >> 8) & 255) / 255, float(hex & 255) / 255, alpha};
}

// ShellPalette names the roles for every panel library. This is what they are here: warm ink, one persimmon
// point, and two local states that stay inside the thing that is pointed at.
Color hudColor(Color (*role)(bool), bool light) {
    if (role == ShellPalette::inkPrimary) return rgb(light ? 0x201b18 : 0xfff9f1);
    if (role == ShellPalette::inkSecondary || role == ShellPalette::inkMuted) return rgb(light ? 0x483c35 : 0xe9dbcd);
    if (role == ShellPalette::accent) return rgb(light ? 0x8d3c1c : 0xffc297);
    if (role == ShellPalette::green) return rgb(light ? 0x285740 : 0xb8dcc0);
    if (role == ShellPalette::amber) return rgb(light ? 0x744a07 : 0xf5d08d);
    if (role == ShellPalette::red) return rgb(light ? 0x942e39 : 0xffbdbb);
    if (role == ShellPalette::surfaceSubtle || role == ShellPalette::surfaceHover) {
        return rgb(light ? 0x201b18 : 0xfff9f1, .05f);
    }
    if (role == ShellPalette::hairline) return rgb(light ? 0x201b18 : 0xfff9f1, .16f);
    return role(light);
}

uiui::Font hudFont(double points, FontWeight weight) {
    const char *name = weight == FontWeight::Semibold ? "Pretendard-SemiBold"
                       : weight == FontWeight::Medium ? "Pretendard-Medium"
                       : weight == FontWeight::Bold   ? "Pretendard-Bold"
                       : weight == FontWeight::Regular ? "Pretendard-Regular" : nullptr;
    if (name) {
        if (const auto font = uiui::Font::named(name, points)) return *font;
    }
    return uiui::Font::systemFont(points, weight);
}

// Keep one copy of the service's image. IPR asks for a premultiplied BGRA staging
// buffer, which may be padded to a larger row stride than the source.
class IconSource final : public ipr::ImageSource {
public:
    explicit IconSource(os_services::ImagePtr image) : image_(std::move(image)) {
        for (size_t i = 3; i < image_->pixels.size(); i += 4) {
            if (image_->pixels[i] != 255) {
                opaque_ = false;
                break;
            }
        }
    }

    ipr::Size pixelSize() const override { return {double(image_->width), double(image_->height)}; }
    bool isOpaque() const override { return opaque_; }

    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &out) const override {
        if (!width || !height || width > out.max_size() / 4 / height) return false;
        out.assign(width * height * 4, 0);
        const auto cols = std::min(width, size_t(image_->width));
        const auto rows = std::min(height, size_t(image_->height));
        for (size_t y = 0; y < rows; ++y) {
            const auto *src = image_->pixels.data() + y * image_->width * 4;
            auto *dst = out.data() + y * width * 4;
            for (size_t x = 0; x < cols; ++x, src += 4, dst += 4) {
                const uint8_t alpha = src[3];
                const auto channel = [&](uint8_t c) {
                    return image_->premultiplied ? std::min(c, alpha) : uint8_t((c * alpha + 127) / 255);
                };
                dst[0] = channel(src[2]);
                dst[1] = channel(src[1]);
                dst[2] = channel(src[0]);
                dst[3] = alpha;
            }
        }
        return true;
    }

private:
    os_services::ImagePtr image_;
    bool opaque_ = true;
};

// Finished pixels, in the renderer's own format.
class PixelSource final : public ipr::ImageSource {
public:
    PixelSource(size_t width, size_t height, std::vector<uint8_t> pixels)
        : width_(width), height_(height), pixels_(std::move(pixels)) {}

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }

    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &out) const override {
        if (width < width_ || height < height_ || width > out.max_size() / 4 / height) return false;
        out.assign(width * height * 4, 0);
        for (size_t y = 0; y < height_; ++y) {
            std::copy_n(pixels_.begin() + long(y * width_ * 4), width_ * 4, out.begin() + long(y * width * 4));
        }
        return true;
    }

private:
    size_t width_, height_;
    std::vector<uint8_t> pixels_;
};

// Nothing is painted on the glass, so what is behind it reaches the letters. Ink that must be read therefore
// brings its own ground: its exact shape, grown by one physical pixel in the opposite tone. Over a backdrop
// that suits the ink this melts into the edge; over one that does not, it is what the stroke stands out from.
class BackedGlyphs {
public:
    // What of the source goes to `origin`: its first pixel, the middle of what is drawn, or that's left edge
    enum class Anchor { Canvas, InkCenter, InkLeading };

    void show(uiui::View &view, const ipr::ImageSource &source, double scale, ipr::Point origin, Anchor anchor) {
        const auto size = source.pixelSize();
        const auto width = size_t(std::ceil(size.width)), height = size_t(std::ceil(size.height));
        std::vector<uint8_t> glyphs;
        if (!width || !height || !source.rasterize(width, height, size, glyphs)) return clear();

        const size_t outWidth = width + 2, outHeight = height + 2;
        std::vector<uint8_t> out(outWidth * outHeight * 4);
        const auto coverage = [&](long x, long y) {
            return x < 0 || y < 0 || x >= long(width) || y >= long(height) ? 0 : int(glyphs[(size_t(y) * width + size_t(x)) * 4 + 3]);
        };
        const auto ground = ink(support).components(view.traitCollection());
        const float channels[] = {ground.blue, ground.green, ground.red, 1};
        long left = long(width), right = -1, top = long(height), bottom = -1;
        for (long y = -1; y <= long(height); ++y) {
            for (long x = -1; x <= long(width); ++x) {
                const int own = coverage(x, y);
                if (own > 24) {
                    left = std::min(left, x), right = std::max(right, x);
                    top = std::min(top, y), bottom = std::max(bottom, y);
                }
                const int beside = std::max({own, coverage(x - 1, y), coverage(x + 1, y), coverage(x, y - 1), coverage(x, y + 1)});
                const int corner = std::max({coverage(x - 1, y - 1), coverage(x + 1, y - 1), coverage(x - 1, y + 1), coverage(x + 1, y + 1)});
                const int grown = std::max(beside, corner / 2);
                if (!grown) continue;
                auto *pixel = out.data() + (size_t(y + 1) * outWidth + size_t(x + 1)) * 4;
                const float under = float(grown) * float(255 - own) / 255;
                for (int c = 0; c < 4; ++c) {
                    const int glyph = own ? glyphs[(size_t(y) * width + size_t(x)) * 4 + size_t(c)] : 0;
                    pixel[c] = uint8_t(std::min(255.f, float(glyph) + channels[c] * under + .5f));
                }
            }
        }
        if (right < left) return clear();
        double px = std::round(origin.x * scale), py = std::round(origin.y * scale);
        if (anchor != Anchor::Canvas) {
            px = anchor == Anchor::InkLeading ? px - double(left) : std::round(origin.x * scale - double(left + right + 1) / 2);
            py = std::round(origin.y * scale - double(top + bottom + 1) / 2);
        }
        if (!layer_) layer_ = std::make_shared<ipr::Layer>();
        if (layer_->superlayer() != view.layer().get()) view.layer()->addSublayer(layer_);
        layer_->setFrame({(px - 1) / scale, (py - 1) / scale, double(outWidth) / scale, double(outHeight) / scale});
        const auto image = uiui::Image::fromSource(std::make_shared<PixelSource>(outWidth, outHeight, std::move(out)), scale);
        layer_->setContent(image->makeContent());
    }

    void clear() {
        if (layer_) layer_->setContent(nullptr);
    }

private:
    std::shared_ptr<ipr::Layer> layer_;
};

double scaleOf(const uiui::View &view) {
    const double scale = view.traitCollection().displayScale;
    return scale > 0 ? scale : 1;
}

// UiUi sets the text: shaping, fallback, truncation, baseline. The pixels it drew are taken over as they are.
class BackedLabel final : public uiui::Label {
protected:
    void layoutSubviews() override {
        Label::layoutSubviews();
        const auto drawn = std::dynamic_pointer_cast<ipr::ImageContent>(layer()->content());
        if (drawn) {
            glyphs_.show(*this, *drawn->source(), scaleOf(*this), {}, BackedGlyphs::Anchor::Canvas);
            setLayerContents(nullptr);
        } else if (text().empty()) {
            glyphs_.clear();
        }
    }

private:
    BackedGlyphs glyphs_;
};

// The same for a symbol. Its ink, not its canvas, sits in the middle of the frame, or at its left edge.
class BackedSymbol final : public uiui::ImageView {
protected:
    void layoutSubviews() override {
        ImageView::layoutSubviews();
        layer()->setContent(nullptr);
        if (!image()) return glyphs_.clear();
        const double scale = scaleOf(*this);
        const auto symbol = image()
                                ->applyingSymbolConfiguration(uiui::ImageSymbolConfiguration::withDisplayScale(scale))
                                ->withTintColor(tintColor().resolvedColor(traitCollection()));
        const auto [width, height] = bounds().size;
        const bool leading = layer()->contentGravity() == ipr::ContentGravity::Left;
        glyphs_.show(*this, *symbol->source(), scale, {leading ? 0 : width / 2, height / 2},
                     leading ? BackedGlyphs::Anchor::InkLeading : BackedGlyphs::Anchor::InkCenter);
    }
    void tintColorDidChange() override {
        ImageView::tintColorDidChange();
        setNeedsLayout();
    }
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        ImageView::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    BackedGlyphs glyphs_;
};

// The public PressableView holds arbitrary imagery and two action callbacks.
// Button owns tracking, drag cancellation, pointer effects and action dispatch.
class MouseButton final : public uiui::Button {
public:
    bool secondary = false;

protected:
    bool beginTracking(const std::shared_ptr<uiui::Touch> &touch, const uiui::Event &event) override {
        secondary = event.buttonMask() == EventButtonMask::Secondary;
        return uiui::Button::beginTracking(touch, event);
    }
};

class ButtonHost final : public PressableView {
public:
    const std::shared_ptr<MouseButton> control = std::make_shared<MouseButton>();

    // The picture gives way under the finger at once and comes back on a spring. The surface stays.
    void setPictureDown(bool down) {
        if (down == down_) return;
        down_ = down;
        const auto change = [this, down] {
            for (const auto &view : subviews()) {
                if (view != control) view->setTransform(down ? ipr::Transform3D::scale(.975, .975) : ipr::Transform3D{});
            }
        };
        if (down) return View::performWithoutAnimation(change);
        const auto spring = uiui::Spring::fromSettlingDuration(.16, 1);
        View::animateSpring(spring.duration(), spring.bounce(), 0, 0, {}, change);
    }

protected:
    void layoutSubviews() override {
        PressableView::layoutSubviews();
        control->setFrame(bounds());
    }

private:
    bool down_ = false;
};

} // namespace

// What stands beside a stroke: the opposite tone, never a surface of its own.
Color support(bool light) { return rgb(light ? 0xe6dccd : 0x413933); }

std::shared_ptr<const uiui::Image> rgbaImageToUiUi(const os_services::ImagePtr &image, double scale) {
    if (!image || image->width <= 0 || image->height <= 0 || !std::isfinite(scale) || scale <= 0 ||
        size_t(image->width) > std::numeric_limits<size_t>::max() / 4 / size_t(image->height) ||
        image->pixels.size() != size_t(image->width) * image->height * 4) return nullptr;
    return uiui::Image::fromSource(std::make_shared<IconSource>(image), scale);
}

std::shared_ptr<uiui::VisualEffectView> makeCompositorGlassCard(double radius, uiui::GlassEffectStyle style) {
    auto glass = std::make_shared<uiui::VisualEffectView>(uiui::GlassEffect::effectWithStyle(style));
    glass->setContinuousCornerRadius(radius);
    return glass;
}

void applyPanelProfile(uiui::LinuxHost &host, const std::shared_ptr<uiui::VisualEffectView> &card,
                       uiui::wayland::GlassProfile profile) {
    host.setGlassProfile(card, profile);
    host.setAdaptiveAppearance(true);
}

void enableHover(uiui::LinuxHost &host) {
    // Keep the Wayland cursor. Locking it suppresses Button's native pointer interaction.
    host.windowScene()->setPlatformPointerHovers(true);
}

// Core's own panels no longer put one on their glass; it stays for whoever builds against the header.
std::shared_ptr<uiui::View> makeTextVeil(double radius) {
    auto veil = std::make_shared<uiui::View>();
    veil->setUserInteractionEnabled(false);
    veil->layer()->setCornerRadius(radius);
    veil->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    veil->setBackgroundColor(ink([](bool light) { return light ? rgb(0xfcf7ee, .12f) : rgb(0x211e1a, .18f); }));
    return veil;
}

uiui::Color ink(uiui::Color (*role)(bool)) {
    return Color::dynamic([role](const uiui::TraitCollection &traits) {
        return hudColor(role, traits.userInterfaceStyle != uiui::UserInterfaceStyle::Dark);
    });
}

std::shared_ptr<uiui::Label> makeLabel(double size, FontWeight weight, Color (*role)(bool),
                                       uiui::TextAlignment alignment) {
    auto label = std::make_shared<BackedLabel>();
    label->setUserInteractionEnabled(false);
    label->setShouldAdaptToMaterials(false);
    label->setTextColor(ink(role));
    label->setFont(hudFont(size, weight));
    label->setTextAlignment(alignment);
    label->setLineBreakMode(uiui::LineBreakMode::TruncatingTail);
    return label;
}

std::shared_ptr<uiui::ImageView> makeSymbolView(std::string_view name, double size, Color (*role)(bool),
                                                uiui::ImageSymbolWeight weight) {
    auto view = std::make_shared<BackedSymbol>();
    view->setShouldAdaptToMaterials(false);
    view->setTintColor(ink(role));
    view->setContentGravity(ipr::ContentGravity::Center);
    setSymbol(*view, name, size, weight);
    return view;
}

void setSymbol(uiui::ImageView &view, std::string_view name, double size, uiui::ImageSymbolWeight weight) {
    const auto image = uiui::Image::systemNamed(name, uiui::ImageSymbolConfiguration::withPointSize(size, weight));
    view.setImage(image ? image->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : nullptr);
}

OutlineView::OutlineView(double radius, double width, Color color)
    : shape_(std::make_shared<ipr::ShapeLayer>()), radius_(radius), width_(width), color_(std::move(color)) {
    setUserInteractionEnabled(false);
    layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    layer()->setCornerRadius(radius_);
    shape_->setFills(false);
    shape_->setStroke(ipr::path::StrokeStyle{.width = width_});
    layer()->addSublayer(shape_);
    update();
}

void OutlineView::setOutlineColor(Color color) {
    color_ = std::move(color);
    update();
}

void OutlineView::update() { shape_->setStrokeColor(color_.components(traitCollection())); }

void OutlineView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    update();
}

void OutlineView::layoutSubviews() {
    View::layoutSubviews();
    const auto [w, h] = bounds().size;
    shape_->setFrame(bounds());
    if (w <= width_ || h <= width_) {
        shape_->setPath(std::nullopt);
        return;
    }
    const double inset = width_ / 2;
    const double radius = std::max(0.0, std::min({radius_, w / 2, h / 2}) - inset);
    shape_->setPath(ipr::Path::roundedRectangle({inset, inset, w - width_, h - width_}, radius).data());
}

std::shared_ptr<PressableView> PressableView::create(double radius) {
    auto host = std::make_shared<ButtonHost>();
    host->layer()->setCornerRadius(radius);
    host->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    auto hover = std::make_shared<PanelHoverRecognizer>();
    hover->addTarget(host, &PressableView::hoverDidChange);
    host->addGestureRecognizer(hover);

    const auto &button = host->control;
    uiui::ButtonConfiguration config;
    config.cornerRadius = radius;
    config.contentInsets = {};
    button->setConfiguration(config);
    button->setRequiredButtonMask(EventButtonMask::Primary | EventButtonMask::Secondary);
    button->setPointerStyleProvider([](uiui::Button &control, auto, auto shape) {
        auto hover = uiui::PointerHoverEffect::effectWithPreview(uiui::TargetedPreview(control.superview()));
        hover->setPreferredTintMode(uiui::PointerEffectTintMode::None);
        hover->setPrefersScaledContent(false);
        hover->setPrefersShadow(false);
        return uiui::PointerStyle::styleWithEffect(hover, shape);
    });
    const std::weak_ptr<ButtonHost> weak = host;
    const auto feedback = [weak](const auto &control) {
        if (auto holder = weak.lock()) {
            holder->pressed_ = control->isHighlighted();
            holder->setPictureDown(holder->pressed_);
            holder->updateFill();
        }
    };
    button->addAction(feedback, ControlEvent::TouchDown | ControlEvent::TouchDragEnter | ControlEvent::TouchDragExit);
    button->addAction([weak](const auto &) {
        if (auto holder = weak.lock()) {
            holder->pressed_ = false;
            holder->setPictureDown(false);
            holder->updateFill();
        }
    }, ControlEvent::TouchUpOutside | ControlEvent::TouchCancel | ControlEvent::TouchUpInside);
    button->setAction([weak](const auto &) {
        if (auto holder = weak.lock()) {
            const auto action = holder->control->secondary ? holder->onSecondary : holder->onPrimary;
            if (action) action();
        }
    });
    host->addSubview(button);
    return host;
}

void PressableView::setFill(Fill fill) {
    fill_ = std::move(fill);
    updateFill();
}

void PressableView::setLit(bool lit) {
    lit_ = lit;
    updateFill();
}

void PressableView::resetInteraction() {
    if (auto *holder = dynamic_cast<ButtonHost *>(this)) {
        holder->control->cancelTouchTracking();
        View::performWithoutAnimation([holder] { holder->setPictureDown(false); });
    }
    pressed_ = hovered_ = lit_ = false;
    updateFill();
}

void PressableView::hoverDidChange(uiui::HoverGestureRecognizer &recognizer) {
    const auto state = recognizer.state();
    const bool inside = state == uiui::GestureState::Began || state == uiui::GestureState::Changed;
    if (hovered_ == inside) return;
    hovered_ = inside;
    updateFill();
    if (onHover) onHover(inside);
}

void PressableView::updateFill() {
    const bool lights = lit_ || hovered_;
    const auto change = [&] { setBackgroundColor(pressed_ ? fill_.pressed : lights ? fill_.hovered : fill_.rest); };
    // A touch answers in the same frame, the pointer's coming and going takes a moment
    if (pressed_ || !window()) return change();
    View::animate(lights ? .08 : .11, 0, {uiui::AnimationCurve::EaseOut, 1, false, false, false, true}, change);
}

// A non-button contact continues up the responder chain.
void PressableView::touchesBegan(const uiui::Touches &t, const uiui::Event &e) { View::touchesBegan(t, e); }
void PressableView::touchesMoved(const uiui::Touches &t, const uiui::Event &e) { View::touchesMoved(t, e); }
void PressableView::touchesEnded(const uiui::Touches &t, const uiui::Event &e) { View::touchesEnded(t, e); }
void PressableView::touchesCancelled(const uiui::Touches &t, const uiui::Event &e) { View::touchesCancelled(t, e); }

MonitorRect logicalRect(const os_services::HyprMonitor &monitor) {
    const double scale = monitor.scale > 0 ? monitor.scale : 1;
    const bool rotate = monitor.transform % 2 != 0;
    return {monitor.x, monitor.y, int(std::lround((rotate ? monitor.height : monitor.width) / scale)),
            int(std::lround((rotate ? monitor.width : monitor.height) / scale))};
}

const os_services::HyprMonitor *focusedMonitor(const os_services::HyprlandService *hypr) {
    if (!hypr || hypr->monitors().empty()) return nullptr;
    for (const auto &monitor : hypr->monitors()) {
        if (monitor.focused) return &monitor;
    }
    return &hypr->monitors().front();
}

void DeferredCalls::post(std::function<void()> task) {
    loop_.post([weak = lifetime(), task = std::move(task)] {
        if (!weak.expired()) task();
    });
}

} // namespace os_shell::core
