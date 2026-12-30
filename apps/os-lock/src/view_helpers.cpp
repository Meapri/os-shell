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

std::shared_ptr<uiui::VisualEffectView> regularGlass(double radius) {
    auto glass = std::make_shared<uiui::VisualEffectView>(uiui::GlassEffect::effectWithStyle(uiui::GlassEffectStyle::Regular));
    glass->setContinuousCornerRadius(radius);
    return glass;
}

uiui::ButtonConfiguration buttonStyle(uiui::ButtonConfiguration::Style style, std::string_view glyph, double points,
                                      double radius, std::string_view title) {
    uiui::ButtonConfiguration result;
    result.style = style;
    result.cornerRadius = radius;
    result.contentInsets = {};
    result.image = symbol(glyph, points);
    const bool isFilled = style == uiui::ButtonConfiguration::Style::Filled;
    result.foregroundColor = isFilled ? inkOnFilled() : inkOn(Surface::Glass);
    if (isFilled) result.backgroundColor = filled();
    if (!title.empty()) {
        result.title = std::string(title);
        result.titleFont = uiui::Font::systemFont(14, uiui::FontWeight::Semibold);
        result.imagePadding = 10;
    }
    return result;
}

std::shared_ptr<uiui::Button> makeButton(uiui::ButtonConfiguration style, std::function<void()> action) {
    auto button = std::make_shared<uiui::Button>();
    button->setConfiguration(std::move(style));
    button->setAction([run = std::move(action)](auto) { if (run) run(); });
    return button;
}

std::shared_ptr<uiui::Button> makeTarget(std::function<void()> action) {
    auto button = std::make_shared<uiui::Button>();
    // No highlight under the pointer: there is nothing here to be seen
    button->setPointerStyleProvider([](uiui::Button &, auto, auto) { return std::optional<uiui::PointerStyle>(); });
    button->setAction([run = std::move(action)](auto) { if (run) run(); });
    return button;
}

} // namespace os_lock
