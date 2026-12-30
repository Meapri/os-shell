#include "view_helpers.hpp"

#include <cmath>

namespace os_lock {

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
        uiui::GlassEffect::effectWithStyle(uiui::GlassEffectStyle::Regular)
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
