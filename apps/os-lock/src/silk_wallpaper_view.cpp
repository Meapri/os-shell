#include "silk_wallpaper_view.hpp"

#include "Scene/ImageContent.h"
#include "os_shell/core/wallpaper_panel.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace os_lock {

namespace {

constexpr float kExp = kLockExposure, kKnee = kHighlightKnee, kCeil = kHighlightCeiling;
constexpr float kSpan = kExp - kKnee, kHead = kCeil - kKnee;
constexpr float kSlope = (kSpan - kHead) / (kSpan * kHead);
constexpr float kChromaSoften = .08f;

// Exact 256-entry integer LUT for greyscale Silk wallpapers: 0/255 bit-for-bit identical to the float formula
// across all 256 grey levels and all 4096 dither thresholds, with zero per-pixel float math or branches.
struct GreyHighlightLut {
    std::array<uint8_t, 256> base{};
    std::array<uint16_t, 256> thresh{};

    GreyHighlightLut() {
        for (int v = 0; v < 256; ++v) {
            const float c = float(v);
            const float luma = (19.f * c + 183.f * c + 54.f * c) / (256.f * 255.f);
            const float exposed = luma * kExp;
            const float target = exposed <= kKnee ? exposed : kKnee + (exposed - kKnee) / (1.f + (exposed - kKnee) * kSlope);
            const float gain = luma > 1e-4f ? target / luma : kExp;
            const float rich = 1.f - kChromaSoften * std::max(0.f, 1.f - gain / kExp);
            const float luma255 = luma * 255.f;
            const float mapped = std::clamp((luma255 + (c - luma255) * rich) * gain, 0.f, 255.f);
            const int floored = int(mapped);
            base[size_t(v)] = uint8_t(floored);
            uint16_t cutoff = 4096;
            for (int n = 0; n < 4096; ++n) {
                if (int(mapped + (float(n) + .5f) / 4096.f) > floored) {
                    cutoff = uint16_t(n);
                    break;
                }
            }
            thresh[size_t(v)] = cutoff;
        }
    }
};

// Exact luminance-indexed LUT for custom color wallpapers: integer LUT below the soft knee (57% of luma range)
// and precomputed {luma255, rich, gain} above the knee, eliminating all per-pixel float divisions.
struct ColorHighlightLut {
    static constexpr int kMaxL = 256 * 255;
    int kneeL = 0;
    std::array<uint8_t, 256> linBase{};
    std::array<uint16_t, 256> linThresh{};
    struct HighEntry {
        float luma255;
        float rich;
        float gain;
    };
    std::vector<HighEntry> high;

    ColorHighlightLut() {
        for (int c = 0; c < 256; ++c) {
            const float mapped = float(c) * kExp;
            const int floored = int(mapped);
            linBase[size_t(c)] = uint8_t(floored);
            uint16_t cutoff = 4096;
            for (int n = 0; n < 4096; ++n) {
                if (int(mapped + (float(n) + .5f) / 4096.f) > floored) {
                    cutoff = uint16_t(n);
                    break;
                }
            }
            linThresh[size_t(c)] = cutoff;
        }
        for (int L = 0; L <= kMaxL; ++L) {
            const float luma = float(L) / (256.f * 255.f);
            if (luma * kExp <= kKnee) kneeL = L;
            else break;
        }
        high.resize(size_t(kMaxL - kneeL));
        for (int L = kneeL + 1; L <= kMaxL; ++L) {
            const float luma = float(L) / (256.f * 255.f);
            const float exposed = luma * kExp;
            const float target = kKnee + (exposed - kKnee) / (1.f + (exposed - kKnee) * kSlope);
            const float gain = target / luma;
            const float rich = 1.f - kChromaSoften * std::max(0.f, 1.f - gain / kExp);
            high[size_t(L - kneeL - 1)] = {luma * 255.f, rich, gain};
        }
    }
};

// Gentle exposure pull + C1-continuous Reinhard soft-knee highlight roll-off: eliminates OLED glare while keeping higher
// local contrast across midtones, skin, and highlights than aggressive low-knee compression.
void compressHighlights(std::span<uint8_t> bgra, int width, int height, int stride, bool greyscale) {
    if (greyscale) {
        static const GreyHighlightLut lut;
        const auto *base = lut.base.data();
        const auto *thresh = lut.thresh.data();
        for (int y = 0; y < height; ++y) {
            uint8_t *row = bgra.data() + size_t(y) * size_t(stride);
            auto *row32 = reinterpret_cast<uint32_t *>(row);
            const uint32_t yHash = uint32_t(y) * 2246822519u;
            for (int x = 0; x < width; ++x) {
                uint32_t noise = (uint32_t(x) * 374761393u) ^ yHash;
                noise = (noise ^ (noise >> 15)) * 668265263u;
                const uint8_t v = row[size_t(x) * 4];
                const uint32_t val = uint32_t(base[v]) + uint32_t((noise >> 20) >= thresh[v]);
                row32[x] = 0xFF000000u | (val * 0x010101u);
            }
        }
        return;
    }

    static const ColorHighlightLut lut;
    const int kneeL = lut.kneeL;
    const auto *high = lut.high.data();
    const auto *lb = lut.linBase.data();
    const auto *lt = lut.linThresh.data();
    for (int y = 0; y < height; ++y) {
        uint8_t *row = bgra.data() + size_t(y) * size_t(stride);
        const uint32_t yHash = uint32_t(y) * 2246822519u;
        for (int x = 0; x < width; ++x) {
            uint8_t *at = row + size_t(x) * 4;
            const int b = at[0], g = at[1], r = at[2];
            const int L = 19 * b + 183 * g + 54 * r;
            uint32_t noise = (uint32_t(x) * 374761393u) ^ yHash;
            noise = (noise ^ (noise >> 15)) * 668265263u;
            const uint32_t q = noise >> 20;
            if (L <= kneeL) {
                at[0] = uint8_t(lb[b] + (q >= lt[b]));
                at[1] = uint8_t(lb[g] + (q >= lt[g]));
                at[2] = uint8_t(lb[r] + (q >= lt[r]));
                at[3] = 255;
            } else {
                const auto &e = high[L - kneeL - 1];
                const float dither = (float(int(q)) + .5f) / 4096.f;
                const float l255 = e.luma255, rich = e.rich, gain = e.gain;
                at[0] = uint8_t(int(std::clamp((l255 + (float(b) - l255) * rich) * gain, 0.f, 255.f) + dither));
                at[1] = uint8_t(int(std::clamp((l255 + (float(g) - l255) * rich) * gain, 0.f, 255.f) + dither));
                at[2] = uint8_t(int(std::clamp((l255 + (float(r) - l255) * rich) * gain, 0.f, 255.f) + dither));
                at[3] = 255;
            }
        }
    }
}

} // namespace

LockShades renderLockWallpaper(std::span<uint8_t> bgra, int width, int height, int stride, bool light, float shade) {
    const bool isPicture = os_shell::core::renderWallpaper(bgra, width, height, stride, light, shade);
    if (shade > 0.f) compressHighlights(bgra, width, height, stride, !isPicture);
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

bool SilkPrefetch::take(int width, int height, bool light, float shade, std::vector<uint8_t> &out, bool keepForPeer) {
    join();
    const std::lock_guard lock(mutex_);
    if (width == width_ && height == height_ && light == light_ && shade == shade_ && !pixels_.empty()) {
        if (keepForPeer) {
            out = pixels_;
        } else {
            out = std::move(pixels_);
            std::vector<uint8_t>().swap(pixels_);
            width_ = height_ = 0;
        }
        return true;
    }
    if (!keepForPeer) {
        std::vector<uint8_t>().swap(pixels_);
        width_ = height_ = 0;
    }
    return false;
}

void SilkPrefetch::clear() {
    join();
    const std::lock_guard lock(mutex_);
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
            const bool keepForPeer = prefetch.use_count() > 1;
            if (width == size_t(width_) && height == size_t(height_) &&
                prefetch->take(width_, height_, light_, shade_, pixels, keepForPeer)) {
                return true;
            }
            if (!keepForPeer) prefetch->clear();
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
