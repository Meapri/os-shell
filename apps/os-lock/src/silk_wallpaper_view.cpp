#include "silk_wallpaper_view.hpp"

#include "Scene/ImageContent.h"
#include "os_shell/core/wallpaper_panel.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace os_lock {

namespace {

// Gentle exposure pull + C1-continuous Reinhard soft-knee highlight roll-off: eliminates OLED glare while keeping higher
// local contrast across midtones, skin, and highlights than aggressive low-knee compression.
void compressHighlights(std::span<uint8_t> bgra, int width, int height, int stride) {
    constexpr float kExp = kLockExposure, kKnee = kHighlightKnee, kCeil = kHighlightCeiling;
    constexpr float kSpan = kExp - kKnee, kHead = kCeil - kKnee;
    constexpr float kSlope = (kSpan - kHead) / (kSpan * kHead);
    constexpr float kChromaSoften = .08f;
    for (int y = 0; y < height; ++y) {
        uint8_t *row = bgra.data() + size_t(y) * size_t(stride);
        for (int x = 0; x < width; ++x) {
            uint8_t *at = row + size_t(x) * 4;
            const float b = at[0], g = at[1], r = at[2];
            const float luma = (19.f * b + 183.f * g + 54.f * r) / (256.f * 255.f);
            const float exposed = luma * kExp;
            const float target = exposed <= kKnee ? exposed : kKnee + (exposed - kKnee) / (1.f + (exposed - kKnee) * kSlope);
            const float gain = luma > 1e-4f ? target / luma : kExp;
            const float rich = 1.f - kChromaSoften * std::max(0.f, 1.f - gain / kExp);
            const float luma255 = luma * 255.f;
            uint32_t noise = (uint32_t(x) * 374761393u) ^ (uint32_t(y) * 2246822519u);
            noise = (noise ^ (noise >> 15)) * 668265263u;
            const float dither = (float(int(noise >> 20)) + .5f) / 4096.f;
            const auto map = [&](float channel) {
                return uint8_t(int(std::clamp((luma255 + (channel - luma255) * rich) * gain, 0.f, 255.f) + dither));
            };
            at[0] = map(b);
            at[1] = map(g);
            at[2] = map(r);
            at[3] = 255;
        }
    }
}

} // namespace

LockShades renderLockWallpaper(std::span<uint8_t> bgra, int width, int height, int stride, bool light, float shade) {
    os_shell::core::renderWallpaper(bgra, width, height, stride, light, shade);
    if (shade > 0.f) compressHighlights(bgra, width, height, stride);
    return {shade, shade};
}

void SilkPrefetch::start(int width, int height, bool light, float shade) {
    clear();
    if (width <= 0 || height <= 0) return;
    width_ = width;
    height_ = height;
    light_ = light;
    shade_ = shade;
    worker_ = std::thread([this, width, height, light, shade] {
        pixels_.resize(size_t(width) * size_t(height) * 4);
        renderLockWallpaper(pixels_, width, height, width * 4, light, shade);
    });
}

bool SilkPrefetch::take(int width, int height, bool light, float shade, std::vector<uint8_t> &out) {
    join();
    if (width == width_ && height == height_ && light == light_ && shade == shade_ && !pixels_.empty()) {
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
    SilkSource(int width, int height, bool light, float shade, std::shared_ptr<SilkPrefetch> prefetch = {})
        : width_(width), height_(height), light_(light), shade_(shade), prefetch_(std::move(prefetch)) {}

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool isOpaque() const override { return true; }
    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(width_) || height < size_t(height_)) return false;
        if (auto prefetch = std::exchange(prefetch_, nullptr)) {
            if (width == size_t(width_) && height == size_t(height_) &&
                prefetch->take(width_, height_, light_, shade_, pixels)) {
                return true;
            }
            prefetch->clear();
        }
        pixels.resize(width * height * 4);
        renderLockWallpaper(pixels, width_, height_, int(width * 4), light_, shade_);
        return true;
    }

private:
    int width_, height_;
    bool light_;
    float shade_;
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

void SilkWallpaperView::layoutSubviews() {
    const auto size = bounds().size;
    const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
    const int width = int(std::lround(size.width * scale)), height = int(std::lround(size.height * scale));
    const bool light = isLight(*this);
    if (width <= 0 || height <= 0) return;
    picture_->setFrame({0, 0, size.width, size.height});
    if (width == width_ && height == height_ && light == light_) return;
    // A picture stays as it is, in the light and the dark
    if (width == width_ && height == height_ && shade_.onLight == shade_.onDark && !os_shell::core::wallpaperFile().empty()) return;
    width_ = width;
    height_ = height;
    light_ = light;
    ++rasterizations_;
    picture_->setImage(uiui::Image::fromSource(
        std::make_shared<SilkSource>(width, height, light, shade_.of(light), std::exchange(prefetch_, nullptr)), scale
    ));
}

void SilkWallpaperView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    setNeedsLayout();
}

} // namespace os_lock
