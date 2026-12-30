#pragma once

#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/LiquidLens/LiquidLensView.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "onjeom.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace os_lock {

template <typename T, typename... Args> std::shared_ptr<T> makeView(Args &&...args) {
    auto view = std::make_shared<T>(std::forward<Args>(args)...);
    view->assemble();
    return view;
}

ipr::Rect snapped(ipr::Rect rect, const uiui::View &view);
// Use center and bounds for views that may already be transformed by motion.
void place(uiui::View &view, ipr::Rect rect);
void fade(const std::shared_ptr<uiui::View> &view, double alpha, double duration);

// A lock surface is no glass the compositor could draw: UiUi refracts the wallpaper of our own scene. Nothing is
// painted onto it, no veil, no outline and no shadow. Clear for what is pressed, Regular for what is read.
class Glass final : public uiui::VisualEffectView {
public:
    Glass(uiui::GlassEffectStyle style, double radius);
    void assemble();

protected:
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    void updateTint();
    const uiui::GlassEffectStyle style_;
    const double radius_;
};

uiui::ButtonConfiguration buttonStyle(std::string_view glyph, double points, double radius, std::string_view text = {},
                                      const Type &type = type::strong, Role role = onjeom::ink);

// A button of the SDK, with its tracking, hit testing, title and symbol. Under the pointer its own area takes on a
// trace of ink; while it is held, a lens rises below the symbol and sinks again when it is let go.
class LensButton final : public uiui::Button {
public:
    enum class Feedback { Lens, None };
    explicit LensButton(uiui::ButtonConfiguration config, std::function<void()> action = {}, Feedback feedback = Feedback::Lens);
    void assemble();
    // The one thing to do now is filled with a color of its own
    void setFill(std::optional<Role> fill);
    void resetFeedback();

    void pointerInteractionWillEnterRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                           uiui::PointerInteractionAnimator &) override;
    void pointerInteractionWillExitRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                          uiui::PointerInteractionAnimator &) override;

protected:
    void layoutSubviews() override;
    void stateDidChange() override;

private:
    void updateBed();
    void raiseLens();

    const Feedback feedback_;
    std::shared_ptr<uiui::View> bed_ = std::make_shared<uiui::View>();
    std::shared_ptr<uiui::LiquidLensView> lens_;
    std::optional<Role> fill_;
    bool hovered_ = false;
};

} // namespace os_lock
