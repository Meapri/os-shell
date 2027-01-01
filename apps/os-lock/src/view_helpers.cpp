#include "view_helpers.hpp"

#include "Scene/ImageContent.h"
#include "Source/Application/Internal/GlobalState.h"
#include "os_services/paths.hpp"
#include "os_shell/core/cover_image.hpp"
#include "UiUi/VisualEffects/GlassEffect.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <vector>

namespace os_lock {
namespace {

class RoundPhoto final : public ipr::ImageSource {
public:
    RoundPhoto(std::shared_ptr<const uiui::Image> photo, int side) : photo_(std::move(photo)), side_(side) {}
    ipr::Size pixelSize() const override { return {double(side_), double(side_)}; }
    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(side_) || height < size_t(side_)) return false;
        pixels.assign(width * height * 4, 0);
        if (!os_shell::core::renderCover(*photo_->source(), pixels, side_, side_, int(width * 4))) return false;
        const double radius = side_ / 2.0;
        for (int y = 0; y < side_; ++y) {
            uint8_t *at = pixels.data() + size_t(y) * width * 4;
            for (int x = 0; x < side_; ++x) {
                // How much of the pixel is inside
                const double inside = std::clamp(radius - std::hypot(x + .5 - radius, y + .5 - radius) + .5, 0.0, 1.0);
                for (int c = 0; c < 4; ++c, ++at) *at = uint8_t(*at * inside + .5);
            }
        }
        return true;
    }

private:
    std::shared_ptr<const uiui::Image> photo_;
    int side_;
};

std::shared_ptr<uiui::Label> written(
    std::shared_ptr<uiui::Label> label, double pointSize, uiui::FontWeight weight, uiui::Color color, uiui::TextAlignment alignment
) {
    label->setFont(uiui::Font::systemFont(pointSize, weight));
    label->setTextColor(std::move(color));
    label->setTextAlignment(alignment);
    label->setUserInteractionEnabled(false);
    return label;
}

} // namespace

std::shared_ptr<uiui::Label> makeLabel(
    double pointSize, uiui::FontWeight weight, uiui::Color color, uiui::TextAlignment alignment
) {
    return written(std::make_shared<os_shell::InkLabel>(), pointSize, weight, std::move(color), alignment);
}

std::shared_ptr<uiui::Label> makeWallpaperLabel(double pointSize, uiui::FontWeight weight, uiui::Color color) {
    auto label = written(std::make_shared<uiui::Label>(), pointSize, weight, std::move(color), uiui::TextAlignment::Center);
    addSoftShadow(*label, pointSize < 16 ? 2.5 : 3.5, 1, 0.7f); // thin strokes make a thin shadow
    return label;
}

std::shared_ptr<PressableView> PressableView::create(double cornerRadius) {
    auto view = std::make_shared<PressableView>();
    view->layer()->setCornerRadius(cornerRadius);
    view->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    auto hover = std::make_shared<HoverRecognizer>();
    hover->addTarget(view, &PressableView::hoverDidChange);
    view->addGestureRecognizer(hover);
    return view;
}

void PressableView::setFill(Fill fill) {
    fill_ = std::move(fill);
    updateFill();
}

void PressableView::resetInteraction() {
    hovered_ = pressed_ = inside_ = false;
    updateFill();
}

void PressableView::updateFill() {
    setBackgroundColor(pressed_ && inside_ ? fill_.pressed : hovered_ ? fill_.hovered : fill_.rest);
}

void PressableView::hoverDidChange(uiui::HoverGestureRecognizer &recognizer) {
    const auto state = recognizer.state();
    const bool hovered = state == uiui::GestureState::Began || state == uiui::GestureState::Changed;
    if (hovered == hovered_) return;
    hovered_ = hovered;
    updateFill();
    if (onHover) onHover(hovered);
}

void PressableView::touchesBegan(const uiui::Touches &, const uiui::Event &event) {
    pressed_ = inside_ = true;
    button_ = event.buttonMask();
    updateFill();
}

void PressableView::touchesMoved(const uiui::Touches &touches, const uiui::Event &) {
    if (touches.empty()) return;
    const auto point = touches.front()->locationInView(shared_from_this());
    const bool inside = point && pointInside(*point);
    if (inside != inside_) {
        inside_ = inside;
        updateFill();
    }
}

void PressableView::touchesEnded(const uiui::Touches &touches, const uiui::Event &event) {
    touchesMoved(touches, event);
    const bool clicked = pressed_ && inside_;
    pressed_ = inside_ = false;
    updateFill();
    if (!clicked) return;
    // A finger has no button
    const bool secondary = (button_ & uiui::EventButtonMask::Secondary) != uiui::EventButtonMask::None;
    const auto handler = secondary ? onSecondary : onPrimary;
    if (handler) handler();
}

void PressableView::touchesCancelled(const uiui::Touches &, const uiui::Event &) {
    pressed_ = inside_ = false;
    updateFill();
}

SymbolView::SymbolView(std::string name, double pointSize, uiui::Color color, uiui::ImageSymbolWeight weight)
    : name_(std::move(name)), color_(std::move(color)), pointSize_(pointSize), weight_(weight) {}

void SymbolView::assemble() {
    setUserInteractionEnabled(false);
    setTintColor(color_);
    resolve();
}

void SymbolView::setSymbol(std::string name, double pointSize) {
    if (name == name_ && pointSize == pointSize_) return;
    name_ = std::move(name);
    pointSize_ = pointSize;
    resolve();
}

void SymbolView::resolve() {
    scale_ = traitCollection().displayScale;
    auto configuration = uiui::ImageSymbolConfiguration::withPointSize(pointSize_, weight_);
    if (scale_ > 0) configuration.displayScale = scale_;
    const auto image = name_.empty() ? nullptr : uiui::Image::systemNamed(name_, configuration);
    setImage(image ? image->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : nullptr);
    os_shell::shadeInk(*this);
    place();
}

void SymbolView::setBox(ipr::Rect box) {
    box_ = box;
    place();
}

void SymbolView::place() {
    if (!image()) return;
    const auto size = image()->size();
    const auto origin = snapped({box_.origin.x + (box_.size.width - size.width) / 2,
                                 box_.origin.y + (box_.size.height - size.height) / 2, 0, 0}, *this).origin;
    setFrame({origin.x, origin.y, size.width, size.height});
}

void SymbolView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    os_shell::InkImageView::traitCollectionDidChange(previous);
    if (traitCollection().displayScale != scale_) resolve();
}

void useShellGlass() { uiui::GlassEffect::setRegularMaterial(uiui::RegularGlassMaterial::Compositor); }

double parseGlassTint(std::string_view text) {
    text = os_services::trim(text);
    double value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed);
    if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value)) return 0.5;
    return std::clamp(value, 0.0, 1.0);
}

void followGlassTint() {
    const auto text = os_services::readFile(os_services::paths::stateDir() + "/glass-tint");
    uiui::detail::GlobalState::shared().setGlassTintAmount(parseGlassTint(text.value_or("")));
}

double clearGlassTint(double tint) { return std::max(tint, 0.35 + 0.3 * tint); }

std::shared_ptr<uiui::VisualEffectView> makeGlass(double radius) {
    useShellGlass();
    auto glass = std::make_shared<uiui::VisualEffectView>(uiui::GlassEffect::effectWithStyle(uiui::GlassEffectStyle::Clear));
    glass->setGlassTintAmountOverride(clearGlassTint(uiui::detail::GlobalState::shared().glassTintAmount()));
    glass->setContinuousCornerRadius(radius);
    // Colors are drawn as they are on it, as in the shell (core::GlassCard)
    uiui::TraitCollection plain;
    plain.vibrancy = uiui::UserInterfaceVibrancy::None;
    plain.userInterfaceRenderingMode = uiui::UserInterfaceRenderingMode::Standard;
    glass->contentView()->setTraitOverrides(plain);
    return glass;
}

std::shared_ptr<const uiui::Image> roundPhoto(std::shared_ptr<const uiui::Image> photo, double diameter, double displayScale) {
    const int side = std::max(1, int(std::lround(diameter * displayScale)));
    return uiui::Image::fromSource(std::make_shared<RoundPhoto>(std::move(photo), side), displayScale);
}

void addSoftShadow(uiui::View &view, double radius, double offset, float opacity) {
    const auto layer = view.layer();
    layer->setShadowColor(ipr::Color{0, 0, 0, 1});
    layer->setShadowRadius(radius);
    layer->setShadowOffset({0, offset});
    layer->setShadowOpacity(opacity);
}

void fade(const std::shared_ptr<uiui::View> &view, double alpha, double duration) {
    const uiui::AnimationOptions options(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
    uiui::View::animate(duration, 0, options, [&] { view->setAlpha(alpha); });
}

ipr::Rect snapped(ipr::Rect rect, const uiui::View &view) {
    const double scale = view.traitCollection().displayScale > 0 ? view.traitCollection().displayScale : 1;
    const auto snap = [scale](double value) { return std::round(value * scale) / scale; };
    const double left = snap(rect.origin.x), top = snap(rect.origin.y);
    return {left, top, snap(rect.origin.x + rect.size.width) - left, snap(rect.origin.y + rect.size.height) - top};
}

} // namespace os_lock
