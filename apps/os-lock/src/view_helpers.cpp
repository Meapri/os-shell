#include "view_helpers.hpp"

#include <cmath>

namespace os_lock {
namespace {

// Without it UiUi only tells of the pointer where it draws it itself
class HoverRecognizer final : public uiui::HoverGestureRecognizer {
public:
    bool wantsHoverEventsWhilePointerIsLocked() const override { return true; }
};

} // namespace

uiui::Color ink(uiui::Color (*color)(bool light)) {
    return uiui::Color::dynamic([color](const uiui::TraitCollection &traits) {
        return color(traits.userInterfaceStyle != uiui::UserInterfaceStyle::Dark);
    });
}

std::shared_ptr<uiui::Label> makeLabel(
    double pointSize, uiui::FontWeight weight, uiui::Color (*color)(bool light), uiui::TextAlignment alignment
) {
    auto label = std::make_shared<uiui::Label>();
    label->setFont(uiui::Font::systemFont(pointSize, weight));
    label->setTextColor(ink(color));
    label->setTextAlignment(alignment);
    label->setUserInteractionEnabled(false);
    return label;
}

std::shared_ptr<PressableView> PressableView::create(double cornerRadius) {
    auto view = std::make_shared<PressableView>();
    view->layer()->setCornerRadius(cornerRadius);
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
    ImageView::traitCollectionDidChange(previous);
    if (traitCollection().displayScale != scale_) resolve();
}

std::shared_ptr<uiui::VisualEffectView> makeGlass(double radius) {
    auto glass = std::make_shared<uiui::VisualEffectView>(
        uiui::GlassEffect::effectWithStyle(uiui::GlassEffectStyle::Clear)
    );
    glass->setContinuousCornerRadius(radius);
    return glass;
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
