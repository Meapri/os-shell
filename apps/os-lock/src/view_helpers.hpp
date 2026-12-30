#pragma once

#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "ink.hpp"

#include <functional>
#include <memory>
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

// What is read or pressed lies on the SDK's Regular glass, as it is
std::shared_ptr<uiui::VisualEffectView> regularGlass(double radius);

// The SDK's own button with a symbol and, beside it, a title. Plain, or filled for the one thing to do.
uiui::ButtonConfiguration buttonStyle(uiui::ButtonConfiguration::Style style, std::string_view glyph, double points,
                                      double radius, std::string_view title = {});
std::shared_ptr<uiui::Button> makeButton(uiui::ButtonConfiguration style, std::function<void()> action);
// An area that can be pressed over something else, and shows nothing of its own
std::shared_ptr<uiui::Button> makeTarget(std::function<void()> action);

} // namespace os_lock
