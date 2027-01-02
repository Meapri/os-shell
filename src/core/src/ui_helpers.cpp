#include "os_shell/core/ui_helpers.hpp"
#include "os_shell/accent.hpp"
#include "os_shell/glass.hpp"

#include "Path/Path.h"
#include "Scene/ImageContent.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace os_shell::core {
namespace {

using uiui::Color;
using uiui::View;

Color grey(float white, float alpha) { return Color::withWhite(white).withAlphaComponent(alpha); }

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

} // namespace

std::shared_ptr<const uiui::Image> rgbaImageToUiUi(const os_services::ImagePtr &image, double scale) {
    if (!image || image->width <= 0 || image->height <= 0 || !std::isfinite(scale) || scale <= 0 ||
        size_t(image->width) > std::numeric_limits<size_t>::max() / 4 / size_t(image->height) ||
        image->pixels.size() != size_t(image->width) * image->height * 4) return nullptr;
    return uiui::Image::fromSource(std::make_shared<IconSource>(image), scale);
}

// ---- Tones ----

namespace tone {
Color ink(bool light) { return light ? grey(0, .70f) : grey(1, 1); }
Color sub(bool light) { return light ? grey(0, .70f) : grey(1, .86f); }
Color part(bool light) { return accent::glassPart(light); }
Color pill(bool light) { return grey(1, light ? .70f : .11f); }
Color faint(bool light) { return light ? grey(0, .08f) : grey(1, .06f); }
} // namespace tone

Color ink(Color (*tone)(bool)) {
    return Color::dynamic([tone](const uiui::TraitCollection &traits) {
        return tone(traits.userInterfaceStyle != uiui::UserInterfaceStyle::Dark);
    });
}

// ---- Glass ----

GlassCard::GlassCard() : VisualEffectView(uiui::GlassEffect::effectWithStyle(kGlassStyle)) {
    uiui::TraitCollection plain;
    plain.vibrancy = uiui::UserInterfaceVibrancy::None;
    plain.userInterfaceRenderingMode = uiui::UserInterfaceRenderingMode::Standard;
    content_->setTraitOverrides(plain);
    content_->setTintColor(ink(tone::ink));
}

void GlassCard::layoutSubviews() {
    VisualEffectView::layoutSubviews();
    content_->setFrame(bounds());
}

std::shared_ptr<GlassCard> makeCompositorGlassCard(double radius) {
    auto card = std::make_shared<GlassCard>();
    card->setContinuousCornerRadius(radius);
    card->contentView()->addSubview(card->content());
    return card;
}

void enableHover(uiui::LinuxHost &host) {
    // Keep the Wayland cursor. Locking it suppresses Button's native pointer interaction.
    host.windowScene()->setPlatformPointerHovers(true);
}

// ---- Writing and signs ----

std::shared_ptr<uiui::Label> makeLabel(double size, uiui::FontWeight weight, Color (*tone)(bool),
                                       uiui::TextAlignment alignment) {
    auto label = std::make_shared<InkLabel>();
    label->setUserInteractionEnabled(false);
    label->setFont(uiui::Font::systemFont(size, weight));
    label->setTextColor(ink(tone));
    label->setTextAlignment(alignment);
    label->setLineBreakMode(uiui::LineBreakMode::TruncatingTail);
    return label;
}

std::shared_ptr<const uiui::Image> symbolImage(std::string_view name, double size, uiui::ImageSymbolWeight weight) {
    const auto image = uiui::Image::systemNamed(name, uiui::ImageSymbolConfiguration::withPointSize(size, weight));
    return image ? image->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : nullptr;
}

std::shared_ptr<uiui::ImageView> makeSymbolView(Color (*tone)(bool)) {
    auto view = std::make_shared<InkImageView>();
    view->setUserInteractionEnabled(false);
    view->setTintColor(ink(tone));
    return view;
}

void placeImage(uiui::ImageView &view, std::shared_ptr<const uiui::Image> image, ipr::Point center) {
    const double scale = view.traitCollection().displayScale > 0 ? view.traitCollection().displayScale : 1;
    if (image && image->isSymbolImage()) {
        image = image->applyingSymbolConfiguration(uiui::ImageSymbolConfiguration::withDisplayScale(scale));
    }
    view.setImage(image);
    shadeInk(view);
    const auto size = image ? image->size() : ipr::Size{};
    const auto pixel = [scale](double x) { return std::round(x * scale) / scale; };
    view.setFrame({pixel(center.x - size.width / 2), pixel(center.y - size.height / 2), size.width, size.height});
}

// ---- Buttons ----

std::shared_ptr<PillButton> PillButton::create(double radius) {
    auto button = std::make_shared<PillButton>();
    uiui::ButtonConfiguration config;
    config.contentInsets = {};
    config.cornerRadius = radius;
    config.foregroundColor = ink(tone::ink);
    config.backgroundColor = Color::clear();
    config.titleFont = uiui::Font::systemFont(13.5, uiui::FontWeight::Semibold);
    button->setConfiguration(std::move(config));
    button->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    button->layer()->setShadowColor(ipr::Color{0, 0, 0, 1});
    button->layer()->setShadowRadius(kPillShadowRadius);
    button->layer()->setShadowOffset({0, kPillShadowOffset});

    button->setRequiredButtonMask(uiui::EventButtonMask::Primary | uiui::EventButtonMask::Secondary);
    button->setAction([](const auto &control) {
        const auto &self = static_cast<const PillButton &>(*control);
        const auto action = self.secondary_ ? self.onSecondary : self.onPrimary;
        if (action) action();
    });
    // The pill is what answers to the pointer: no second one from the system, and no growing
    button->setPointerStyleProvider([](uiui::Button &control, auto, auto shape) {
        auto effect = uiui::PointerHoverEffect::effectWithPreview(uiui::TargetedPreview(control.shared_from_this()));
        effect->setPreferredTintMode(uiui::PointerEffectTintMode::None);
        effect->setPrefersScaledContent(false);
        effect->setPrefersShadow(false);
        return uiui::PointerStyle::styleWithEffect(effect, shape);
    });
    auto hover = std::make_shared<PanelHoverRecognizer>();
    hover->addTarget(button, &PillButton::hoverDidChange);
    button->addGestureRecognizer(hover);
    return button;
}

void PillButton::apply(const std::function<void(uiui::ButtonConfiguration &)> &change) {
    auto config = *configuration();
    change(config);
    setConfiguration(std::move(config));
}

void PillButton::setImage(std::shared_ptr<const uiui::Image> image) {
    apply([&](auto &config) {
        config.image = std::move(image);
        config.title.reset();
    });
}

void PillButton::setText(std::string text) {
    apply([&](auto &config) {
        config.image = nullptr;
        config.title = std::move(text);
    });
}

void PillButton::setFill(Fill fill) {
    if (fill == fill_) return;
    fill_ = fill;
    apply([fill](auto &config) {
        config.backgroundColor = fill == Fill::Pill    ? ink(tone::pill)
                                 : fill == Fill::Faint ? ink(tone::faint)
                                                       : Color::clear();
    });
    layer()->setShadowOpacity(fill == Fill::Pill ? kPillShadowOpacity : 0);
}

void PillButton::setFillInsets(uiui::ButtonInsets insets) {
    fillInsets_ = insets;
    setNeedsLayout();
}

void PillButton::resetInteraction() {
    cancelTouchTracking();
    hovered_ = false;
}

ipr::Rect PillButton::backgroundRectForBounds(ipr::Rect bounds) const {
    const auto &by = fillInsets_;
    return {bounds.origin.x + by.left, bounds.origin.y + by.top, bounds.size.width - by.left - by.right,
            bounds.size.height - by.top - by.bottom};
}

bool PillButton::beginTracking(const std::shared_ptr<uiui::Touch> &touch, const uiui::Event &event) {
    secondary_ = event.buttonMask() == uiui::EventButtonMask::Secondary;
    return Button::beginTracking(touch, event);
}

void PillButton::layoutSubviews() {
    InkedControl::layoutSubviews();
    const auto pill = backgroundRectForBounds(bounds());
    const double radius = std::min({configuration()->cornerRadius, pill.size.width / 2, pill.size.height / 2});
    layer()->setShadowPath(radius > 0 ? std::optional(ipr::Path::roundedRectangle(pill, radius).data()) : std::nullopt);
}

void PillButton::hoverDidChange(uiui::HoverGestureRecognizer &recognizer) {
    const auto state = recognizer.state();
    const bool inside = state == uiui::GestureState::Began || state == uiui::GestureState::Changed;
    if (hovered_ == inside) return;
    hovered_ = inside;
    if (onHover) onHover(inside);
}

// ---- Outputs ----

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
