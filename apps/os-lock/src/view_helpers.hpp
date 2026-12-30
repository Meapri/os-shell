#pragma once

#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "os_shell/core/ui_helpers.hpp"

#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace os_lock {

using os_shell::ShellPalette;
using os_shell::core::ink;
using os_shell::core::makeLabel;
using os_shell::core::PressableView;

// A view can take subviews only once something shares ownership of it, which is after its constructor.
template <typename View, typename... Arguments> std::shared_ptr<View> makeView(Arguments &&...arguments) {
    auto view = std::make_shared<View>(std::forward<Arguments>(arguments)...);
    view->assemble();
    return view;
}

// An SF symbol in one color, centered in a box on whole pixels. It is drawn again when the display scale changes, and may be
// made before there is a display: the controller exists before its host does.
class SymbolView final : public uiui::ImageView {
public:
    SymbolView(std::string name, double pointSize, uiui::Color color,
               uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);
    void assemble();
    void setSymbol(std::string name, double pointSize);
    void setBox(ipr::Rect box);

protected:
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    void resolve();
    void place();
    std::string name_;
    ipr::Rect box_{};
    uiui::Color color_;
    double pointSize_, scale_ = 0;
    uiui::ImageSymbolWeight weight_;
};

// UiUi's own refracting glass: it lies over the wallpaper of the same scene.
std::shared_ptr<uiui::VisualEffectView> makeGlass(double radius);

// Keeps text that lies directly on the wallpaper apart from the folds behind it
void addSoftShadow(uiui::View &view, double radius, double offset, float opacity);

// From where it is on screen now
void fade(const std::shared_ptr<uiui::View> &view, double alpha, double duration);

// Whole device pixels, so text and hairlines stay sharp
ipr::Rect snapped(ipr::Rect rect, const uiui::View &view);

} // namespace os_lock
