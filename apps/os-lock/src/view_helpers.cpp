#include "view_helpers.hpp"

#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/VisualEffects/GlassEffect.h"

#include <algorithm>
#include <cmath>

namespace os_lock {

ipr::Rect snapped(ipr::Rect rect, const uiui::View &view) {
    const double scale = std::max(1., view.traitCollection().displayScale);
    const auto snap = [scale](double v) { return std::round(v * scale) / scale; };
    const auto [x, y] = rect.origin;
    return {snap(x), snap(y), snap(x + rect.size.width) - snap(x), snap(y + rect.size.height) - snap(y)};
}

void place(uiui::View &view, ipr::Rect rect) {
    const auto frame = snapped(rect, view);
    const auto [w, h] = frame.size;
    view.setBounds({0, 0, w, h});
    view.setCenter({frame.origin.x + w / 2, frame.origin.y + h / 2});
}

void fade(const std::shared_ptr<uiui::View> &view, double alpha, double duration) {
    if (view->alpha() == alpha) return;
    if (!view->window() || duration <= 0) {
        view->setAlpha(alpha);
        return;
    }
    uiui::View::animate(duration, 0, {uiui::AnimationCurve::EaseOut, 1, false, false, false, true},
                        [view, alpha] { view->setAlpha(alpha); });
}

// ---- Glass ----

Glass::Glass(uiui::GlassEffectStyle style, double radius)
    : VisualEffectView(uiui::GlassEffect::effectWithStyle(style)), style_(style), radius_(radius) {}

void Glass::assemble() {
    setContinuousCornerRadius(radius_);
    contentView()->setShouldAdaptToMaterials(false);
    updateTint();
}

// At the SDK's own amount, Regular fills its light face with 20 % white. The compositor's has 6 %, as this then has.
void Glass::updateTint() {
    if (style_ != uiui::GlassEffectStyle::Regular) return;
    const bool light = traitCollection().userInterfaceStyle != uiui::UserInterfaceStyle::Dark;
    setGlassTintAmountOverride(light ? std::optional(.15) : std::nullopt);
}

void Glass::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    VisualEffectView::traitCollectionDidChange(previous);
    updateTint();
}

// ---- Buttons ----

uiui::ButtonConfiguration buttonStyle(std::string_view glyph, double points, double radius, std::string_view text,
                                      const Type &type, Role role) {
    uiui::ButtonConfiguration style;
    style.contentInsets = {};
    style.cornerRadius = radius;
    style.foregroundColor = tone(role);
    style.image = symbol(glyph, points);
    if (!text.empty()) {
        style.title = std::string(text);
        style.titleFont = typeface(type);
        style.fontSize = type.size;
        style.imagePadding = 8;
    }
    return style;
}

LensButton::LensButton(uiui::ButtonConfiguration config, std::function<void()> action, Feedback feedback)
    : feedback_(feedback) {
    setConfiguration(std::move(config));
    setAutomaticallyUpdatesConfiguration(false); // the ink stays as strong as it is when pressed
    setShouldAdaptToMaterials(false);
    if (action) setAction([run = std::move(action)](auto) { run(); });
}

void LensButton::assemble() {
    bed_->setUserInteractionEnabled(false);
    insertSubview(bed_, 0);
    setPointerStyleProvider([](uiui::Button &button, auto, auto shape) {
        auto effect = uiui::PointerHoverEffect::effectWithPreview(uiui::TargetedPreview(button.shared_from_this()));
        effect->setPreferredTintMode(uiui::PointerEffectTintMode::None);
        effect->setPrefersScaledContent(false);
        effect->setPrefersShadow(false);
        return uiui::PointerStyle::styleWithEffect(std::move(effect), std::move(shape));
    });
}

void LensButton::setFill(std::optional<Role> fill) {
    if (fill_ == fill) return;
    fill_ = fill;
    updateBed();
}

void LensButton::updateBed() {
    if (feedback_ == Feedback::None) return;
    bed_->setBackgroundColor(fill_ ? tone(*fill_) : isHighlighted() ? tone(onjeom::press)
                             : hovered_ && isEnabled() ? tone(onjeom::hover) : uiui::Color::clear());
}

void LensButton::layoutSubviews() {
    Button::layoutSubviews();
    bed_->setFrame(bounds());
    const auto [w, h] = bounds().size;
    bed_->layer()->setCornerRadius(std::min(w, h) / 2);
    bed_->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    if (lens_) {
        lens_->setFrame(bounds());
        lens_->setLensGeometry({w / 2, h / 2}, {w, h}, {w + 4, h + 4});
    }
}

void LensButton::raiseLens() {
    if (!lens_) {
        lens_ = std::make_shared<uiui::LiquidLensView>(uiui::LiquidLensStyle::Small);
        lens_->setRestingBackgroundColor(uiui::Color::clear());
        lens_->setRestingShadow(uiui::LiquidLensRestingShadow{});
        lens_->setWarpsContentBelow(true);
        bed_->addSubview(lens_);
        // Within the button, so that it leaves with it
        lens_->setLiftedContainerView(bed_);
        setNeedsLayout();
        layoutIfNeeded();
    }
    lens_->setLifted(true);
}

void LensButton::pointerInteractionWillEnterRegion(uiui::PointerInteraction &,
    const std::shared_ptr<uiui::PointerRegion> &, uiui::PointerInteractionAnimator &) {
    hovered_ = true;
    updateBed();
}

void LensButton::pointerInteractionWillExitRegion(uiui::PointerInteraction &,
    const std::shared_ptr<uiui::PointerRegion> &, uiui::PointerInteractionAnimator &) {
    hovered_ = false;
    updateBed();
}

void LensButton::stateDidChange() {
    Button::stateDidChange();
    updateBed();
    if (feedback_ == Feedback::None) return;
    // Only while it is held: a raised lens is drawn again with every frame
    if (isEnabled() && isHighlighted() && window()) raiseLens();
    else if (lens_ && lens_->isLifted()) lens_->setLifted(false);
}

void LensButton::resetFeedback() {
    cancelTouchTracking();
    hovered_ = false;
    if (lens_) lens_->forceUnliftWithoutAnimations();
    updateBed();
}

} // namespace os_lock
