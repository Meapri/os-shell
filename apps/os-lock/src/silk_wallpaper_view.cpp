#include "silk_wallpaper_view.hpp"

#include "Scene/ImageContent.h"
#include "os_shell/core/wallpaper_panel.hpp"

#include <cmath>
#include <numbers>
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
    setClipsToBounds(true);
    addSubview(picture_);
}

void SilkWallpaperView::setZoomed(bool zoomed) {
    const double scale = zoomed ? os_shell::core::kLockZoom : 1;
    picture_->setTransform(ipr::Transform3D::scale(scale, scale));
}

void SilkWallpaperView::zoomIn(double since) {
    // The same spring from where it is by now, at the speed it has there
    const double pace = 2 * std::numbers::pi / os_shell::core::kLockZoomSettle, way = pace * since;
    const double scale = os_shell::core::kLockZoom + (1 - os_shell::core::kLockZoom) * (1 + way) * std::exp(-way);
    if (since > 0) uiui::View::performWithoutAnimation([&] { picture_->setTransform(ipr::Transform3D::scale(scale, scale)); });
    uiui::View::animateSpring(os_shell::core::kLockZoomSettle, 0, pace * way / (1 + way), 0, {}, [this] { setZoomed(true); });
}

void SilkWallpaperView::zoomOut() {
    uiui::View::animateSpring(os_shell::core::kLockZoomSettle, 0, 0, 0, {}, [this] { setZoomed(false); });
}

void SilkWallpaperView::layoutSubviews() {
    const auto size = bounds().size;
    const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
    const int width = int(std::lround(size.width * scale)), height = int(std::lround(size.height * scale));
    const bool light = isLight(*this);
    if (width <= 0 || height <= 0) return;
    // Not its frame: it may be zoomed
    picture_->setBounds({0, 0, size.width, size.height});
    picture_->setCenter({size.width / 2, size.height / 2});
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

} // namespace os_lock
