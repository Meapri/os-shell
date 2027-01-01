// The one glass of the shell, for the bar, the menus and every panel. lumen-glass draws it, and all of its profiles are the
// same glass: crisp at the rim, too soft in the middle for the text behind it to be read into the text on it.
#pragma once

#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "UiUi/VisualEffects/GlassEffect.h"
#include "UiUiLinux/LumenGlassWire.h"

#include <memory>

namespace os_shell {

inline constexpr auto kGlassStyle = uiui::GlassEffectStyle::Regular;
inline constexpr auto kGlassProfile = uiui::wayland::GlassProfile::Regular; // the same for lumen-glass

inline std::shared_ptr<uiui::VisualEffectView> makeShellGlass(double radius) {
    auto view = std::make_shared<uiui::VisualEffectView>(uiui::GlassEffect::effectWithStyle(kGlassStyle));
    view->setContinuousCornerRadius(radius);
    return view;
}

} // namespace os_shell
