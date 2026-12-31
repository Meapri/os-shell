// The one glass of the shell, for the bar, the menus and every panel: Clear, so that the wallpaper keeps its colors,
// with all that shows through it blurred, so that no text behind it can be read into the text on it.
#pragma once

#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "UiUi/VisualEffects/GlassEffect.h"
#include "UiUiLinux/LumenGlassWire.h"

#include <memory>

namespace os_shell {

inline constexpr auto kGlassStyle = uiui::GlassEffectStyle::Clear;
inline constexpr auto kGlassProfile = uiui::wayland::GlassProfile::Clear; // the same for lumen-glass

// For the frames that UiUi draws itself: lumen-glass has this amount for Clear on its own
inline void blurAll(uiui::VisualEffectView &glass) { glass.setGlassTintAmountOverride(1.0); }

inline std::shared_ptr<uiui::VisualEffectView> makeShellGlass(double radius) {
    auto view = std::make_shared<uiui::VisualEffectView>(uiui::GlassEffect::effectWithStyle(kGlassStyle));
    blurAll(*view);
    view->setContinuousCornerRadius(radius);
    return view;
}

} // namespace os_shell
