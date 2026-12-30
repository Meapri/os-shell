// The desktop's silk wallpaper, painted by the same code (os_shell::core::renderSilk), so that locking and
// unlocking change nothing behind the controls. Computed once per size, scale and appearance.
#pragma once

#include "UiUi/Views/ImageView/ImageView.h"

#include <memory>

namespace ipr {
class GradientLayer;
} // namespace ipr

namespace os_lock {

class SilkWallpaperView final : public uiui::View {
public:
    SilkWallpaperView();
    void assemble();
    int rasterizations() const { return rasterizations_; }

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    std::shared_ptr<uiui::ImageView> picture_ = std::make_shared<uiui::ImageView>();
    int width_ = 0, height_ = 0, rasterizations_ = 0;
    bool light_ = true;
};

// Quiets the wallpaper behind the clock and the controls. A view of its own, so that it can fade away and
// leave exactly the desktop's picture.
class VignetteView final : public uiui::View {
public:
    VignetteView();

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    void updateColors();
    std::shared_ptr<ipr::GradientLayer> top_, bottom_;
};

} // namespace os_lock
