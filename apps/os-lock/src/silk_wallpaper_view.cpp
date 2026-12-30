#include "silk_wallpaper_view.hpp"

#include "Scene/GradientLayer.h"
#include "Scene/ImageContent.h"
#include "os_shell/core/wallpaper_panel.hpp"

#include <cmath>
#include <utility>
#include <vector>

namespace os_lock {

void SilkPrefetch::start(int width, int height, bool light) {
    clear();
    if (width <= 0 || height <= 0) return;
    width_ = width;
    height_ = height;
    light_ = light;
    worker_ = std::thread([this, width, height, light] {
        pixels_.resize(size_t(width) * size_t(height) * 4);
        os_shell::core::renderSilk(pixels_, width, height, width * 4, light);
    });
}

bool SilkPrefetch::take(int width, int height, bool light, std::vector<uint8_t> &out) {
    join();
    if (width == width_ && height == height_ && light == light_ && !pixels_.empty()) {
        out = std::move(pixels_);
        pixels_.clear();
        pixels_.shrink_to_fit();
        width_ = height_ = 0;
        return true;
    }
    clear();
    return false;
}

void SilkPrefetch::clear() {
    join();
    std::vector<uint8_t>().swap(pixels_);
    width_ = height_ = 0;
}

void SilkPrefetch::join() {
    if (worker_.joinable()) worker_.join();
}

namespace {

bool isLight(const uiui::View &view) {
    return view.traitCollection().userInterfaceStyle != uiui::UserInterfaceStyle::Dark;
}

// Paints when the renderer asks, instead of keeping 9 MB of pixels beside the ones on the GPU
class SilkSource final : public ipr::ImageSource {
public:
    SilkSource(int width, int height, bool light, std::shared_ptr<SilkPrefetch> prefetch = {})
        : width_(width), height_(height), light_(light), prefetch_(std::move(prefetch)) {}

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool isOpaque() const override { return true; }
    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(width_) || height < size_t(height_)) return false;
        if (auto prefetch = std::exchange(prefetch_, nullptr)) {
            if (width == size_t(width_) && height == size_t(height_) &&
                prefetch->take(width_, height_, light_, pixels)) {
                return true;
            }
            prefetch->clear();
        }
        pixels.resize(width * height * 4);
        os_shell::core::renderSilk(pixels, width_, height_, int(width * 4), light_);
        return true;
    }

private:
    int width_, height_;
    bool light_;
    mutable std::shared_ptr<SilkPrefetch> prefetch_;
};

} // namespace

SilkWallpaperView::SilkWallpaperView() {
    setUserInteractionEnabled(false);
}

void SilkWallpaperView::assemble() {
    addSubview(picture_);
}

void SilkWallpaperView::layoutSubviews() {
    const auto size = bounds().size;
    const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
    const int width = int(std::lround(size.width * scale)), height = int(std::lround(size.height * scale));
    const bool light = isLight(*this);
    if (width <= 0 || height <= 0) return;
    picture_->setFrame({0, 0, size.width, size.height});
    if (width == width_ && height == height_ && light == light_) return;
    width_ = width;
    height_ = height;
    light_ = light;
    ++rasterizations_;
    picture_->setImage(uiui::Image::fromSource(
        std::make_shared<SilkSource>(width, height, light, std::exchange(prefetch_, nullptr)), scale
    ));
}

void SilkWallpaperView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    setNeedsLayout();
}

VignetteView::VignetteView()
    : top_(std::make_shared<ipr::GradientLayer>()), bottom_(std::make_shared<ipr::GradientLayer>()) {
    setUserInteractionEnabled(false);
    for (const auto &gradient : {top_, bottom_}) {
        gradient->setLocations(std::vector<double>{0, 0.45, 1});
        gradient->setNoiseScale(1 / 255.0f); // no banding
        layer()->addSublayer(gradient);
    }
    bottom_->setStartPoint({0.5, 1});
    bottom_->setEndPoint({0.5, 0});
    updateColors();
}

void VignetteView::updateColors() {
    const bool light = isLight(*this);
    // Dark ink wants a brighter top, white ink a darker one
    const auto shades = [light](float edge) {
        const ipr::Color base = light ? ipr::Color{0.98f, 0.985f, 1, 1} : ipr::Color{0.015f, 0.02f, 0.045f, 1};
        std::vector<ipr::Color> colors(3, base);
        colors[0].alpha = edge;
        colors[1].alpha = edge * 0.55f;
        colors[2].alpha = 0;
        return colors;
    };
    top_->setColors(shades(light ? 0.42f : 0.40f));
    bottom_->setColors(shades(light ? 0.34f : 0.46f));
}

void VignetteView::layoutSubviews() {
    const auto size = bounds().size;
    top_->setFrame({0, 0, size.width, size.height * 0.46});
    bottom_->setFrame({0, size.height * 0.5, size.width, size.height * 0.5});
}

void VignetteView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    updateColors();
}

} // namespace os_lock
