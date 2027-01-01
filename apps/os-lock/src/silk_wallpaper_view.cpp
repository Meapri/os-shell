#include "silk_wallpaper_view.hpp"

#include "Scene/ImageContent.h"
#include "os_shell/core/wallpaper_panel.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace os_lock {

// Sixteen parts, each by the light of its mean color, and the mean of those
float perceivedBrightness(std::span<const uint8_t> bgra, int width, int height, int stride) {
    constexpr int kParts = 4, kStep = 4;
    constexpr double kLight[3]{0.0722, 0.7152, 0.2126}; // blue, green, red
    double all = 0;
    for (int part = 0; part < kParts * kParts; ++part) {
        const int column = part % kParts, row = part / kParts;
        uint64_t sum[3]{}, count = 0;
        for (int y = height * row / kParts; y < height * (row + 1) / kParts; y += kStep) {
            for (int x = width * column / kParts; x < width * (column + 1) / kParts; x += kStep, ++count) {
                const uint8_t *at = bgra.data() + size_t(y) * size_t(stride) + size_t(x) * 4;
                for (int c = 0; c < 3; ++c) sum[c] += at[c];
            }
        }
        double light = 0;
        for (int c = 0; c < 3; ++c) {
            const double value = double(sum[c]) / (255. * double(std::max<uint64_t>(count, 1)));
            light += kLight[c] * value * value;
        }
        all += std::sqrt(light);
    }
    return float(all / (kParts * kParts));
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
        os_shell::core::renderWallpaper(pixels_, width, height, width * 4, light, shade);
        brightness_ = perceivedBrightness(pixels_, width, height, width * 4);
    });
}

std::optional<float> SilkPrefetch::brightness(int width, int height, bool light, float shade) {
    join();
    if (width != width_ || height != height_ || light != light_ || shade != shade_ || pixels_.empty()) return std::nullopt;
    return brightness_;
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
        os_shell::core::renderWallpaper(pixels, width_, height_, int(width * 4), light_, shade_);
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
    // Painted now rather than when the renderer asks: the glass over it has to know how bright it is
    auto painted = std::exchange(prefetch_, nullptr);
    auto brightness = painted ? painted->brightness(width, height, light, shade_.of(light)) : std::nullopt;
    if (!brightness) {
        painted = std::make_shared<SilkPrefetch>();
        painted->start(width, height, light, shade_.of(light));
        brightness = painted->brightness(width, height, light, shade_.of(light));
    }
    wantsLightGlass_ = *brightness > kLightGlassAbove;
    picture_->setImage(uiui::Image::fromSource(
        std::make_shared<SilkSource>(width, height, light, shade_.of(light), std::move(painted)), scale
    ));
}

void SilkWallpaperView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    setNeedsLayout();
}

} // namespace os_lock
