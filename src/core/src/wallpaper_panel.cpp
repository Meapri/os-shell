#include "os_shell/core/wallpaper_panel.hpp"

#include "Vulkan/LayerRenderer.h"
#include "os_services/paths.hpp"
#include "os_shell/core/cover_image.hpp"
#include "stripes.hpp"

#include <malloc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <mutex>
#include <vector>

namespace os_shell::core {
namespace {

// ---- Silk ----
//
// Light alone, no dye: cloth in long folds that fan out from the lower left, lit from the upper left. Pearl under a
// light desktop, graphite under a dark one. All lengths are in screen heights.

double hash(int x, int y) {
    unsigned h = unsigned(x) * 374761393u + unsigned(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return double((h ^ (h >> 16)) & 0xffffff) / double(0xffffff);
}

double noise(double x, double y) {
    const int i = int(std::floor(x)), j = int(std::floor(y));
    const auto ease = [](double t) { return t * t * t * (t * (t * 6 - 15) + 10); };
    const double u = ease(x - i), v = ease(y - j);
    return (hash(i, j) * (1 - u) + hash(i + 1, j) * u) * (1 - v) +
           (hash(i, j + 1) * (1 - u) + hash(i + 1, j + 1) * u) * v;
}

double smooth(double from, double to, double x) {
    x = std::clamp((x - from) / (to - from), 0.0, 1.0);
    return x * x * (3 - 2 * x);
}

// How far the cloth comes toward the eye
double relief(double x, double y) {
    const double wx = x + .34 * (noise(x * 1.1 + 3.1, y * 1.1 + 7.7) - .5) + .10 * std::sin(y * 2.1 + .6);
    const double wy = y + .42 * (noise(x * .9 + 11.3, y + 2.9) - .5) + .12 * std::sin(x * 1.7);
    const double across = wx * .62 + wy * 1.05;
    const double wide = std::sin(across * 5.2 + 1.4 * std::sin(wx * 1.3 - .4) + 2.2 * noise(wx * .8, wy * .8));
    const double narrow = std::sin(across * 10.3 - 2 * wx + 3 * noise(wx * 1.1 + 5, wy * 1.1));
    const double slow = std::sin(across * 2.3 + .7);
    const double fine = std::sin(across * 23 + 3.5 * wx + 4 * noise(wx * 1.5 + 9, wy * 1.5));
    return .150 * wide + .040 * narrow * (.5 + .5 * slow) + .0075 * fine * (.5 - .5 * slow) + .12 * slow;
}

// Grey, 0 to 1, at a point of the picture
float greyAt(double x, double y, bool light) {
    constexpr double e = .0012;
    const double gx = (relief(x + e, y) - relief(x - e, y)) / (2 * e);
    const double gy = (relief(x, y + e) - relief(x, y - e)) / (2 * e);
    const double length = 1 / std::sqrt(gx * gx + gy * gy + 1);
    const double diffuse = smooth(-.05, .80, smooth(-.35, 1, (gx * .48 + gy * .62 + .62) * length));
    const double glance = std::max(0., (gx * .27 + gy * .35 + .90) * length);
    const double sheen = std::pow(glance, 14), gloss = std::pow(glance, 60);
    if (light) return float(.50 + .19 * diffuse + .115 * sheen + .03 * gloss);
    const double corner = 1 - .32 * smooth(.5, 1.25, std::hypot((x - .8) / 1.05, y - .45));
    return float((.066 + .145 * diffuse + .115 * sheen + .035 * gloss) * corner);
}

std::array<float, 4> catmullRom(float t) {
    return {((-.5f * t + 1) * t - .5f) * t, (1.5f * t - 2.5f) * t * t + 1, ((-1.5f * t + 2) * t + .5f) * t,
            (.5f * t - .5f) * t * t};
}

void renderSilkRect(std::span<uint8_t> bgra, int fullWidth, int fullHeight, int x0, int y0, int width, int height,
                    int stride, bool light, float shade = 0) {
    if (fullWidth <= 0 || fullHeight <= 0 || width <= 0 || height <= 0 || x0 < 0 || y0 < 0 || x0 + width > fullWidth ||
        y0 + height > fullHeight || stride < width * 4 ||
        bgra.size() < size_t(stride) * size_t(height - 1) + size_t(width) * 4) return;

    // No fold is narrower than a hundred pixels: the light is worked out on a coarse grid of the whole picture, so
    // that every region of it agrees with the rest, and drawn through it as a smooth surface.
    const int step = std::max(1, fullHeight / 300);
    const int firstX = x0 / step - 1, firstY = y0 / step - 1;
    const int columns = (x0 + width - 1) / step + 3 - firstX, rows = (y0 + height - 1) / step + 3 - firstY;
    const bool parallel = int64_t(width) * height >= 512 * 512;
    const float seen = 1 - std::clamp(shade, 0.f, 1.f);
    std::vector<float> grid(size_t(columns) * size_t(rows));
    inStripes(rows, parallel, [&](int from, int to) {
        for (int j = from; j < to; ++j) {
            for (int i = 0; i < columns; ++i) {
                grid[size_t(j) * size_t(columns) + size_t(i)] =
                    seen * greyAt(((firstX + i) * step + .5) / fullHeight, ((firstY + j) * step + .5) / fullHeight, light);
            }
        }
    });

    std::vector<std::array<float, 4>> weights;
    for (int i = 0; i < step; ++i) weights.push_back(catmullRom(float(i) / float(step)));
    inStripes(height, parallel, [&](int from, int to) {
        std::vector<float> line(static_cast<size_t>(columns));
        for (int row = from; row < to; ++row) {
            const int y = y0 + row;
            const auto &down = weights[size_t(y % step)];
            const float *above = grid.data() + size_t(y / step - 1 - firstY) * size_t(columns);
            for (size_t i = 0; i < line.size(); ++i) {
                line[i] = 0;
                for (size_t k = 0; k < 4; ++k) line[i] += down[k] * above[k * line.size() + i];
            }
            uint8_t *out = bgra.data() + size_t(row) * size_t(stride);
            for (int x = x0; x < x0 + width; ++x, out += 4) {
                const auto &across = weights[size_t(x % step)];
                const float *at = line.data() + (x / step - 1 - firstX);
                const float grey = across[0] * at[0] + across[1] * at[1] + across[2] * at[2] + across[3] * at[3];
                // Half a step of noise breaks up the bands of the gradients. The same size gives the same picture.
                const float dither = float(hash(x * 7 + 1, y * 13 + 5)) - .5f;
                out[0] = out[1] = out[2] = uint8_t(std::clamp(grey * 255 + dither, 0.f, 255.f) + .5f);
                out[3] = 255;
            }
        }
    });
}

// Paints on demand: keeping 9 MB of pixels beside the ones on the GPU would be for nothing.
class WallpaperSource final : public ipr::ImageSource {
public:
    WallpaperSource(int width, int height, bool light) : width_(width), height_(height), light_(light) {}

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool isOpaque() const override { return true; }
    // Painted, and the same in the light and the dark
    bool isPicture() const { return isPicture_; }

    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(width_) || height < size_t(height_)) return false;
        const size_t bytes = width * height * 4;
        if (width == size_t(width_) && height == size_t(height_)) {
            pixels.resize(bytes);
        } else {
            pixels.assign(bytes, 0);
        }
        isPicture_ = renderWallpaper(pixels, width_, height_, int(width * 4), light_);
        return true;
    }

    bool rasterizeRegion(ipr::Rect region, std::vector<uint8_t> &pixels) const override {
        if (!wallpaperFile().empty()) return ImageSource::rasterizeRegion(region, pixels);
        const int x0 = int(region.origin.x), y0 = int(region.origin.y);
        const int rw = int(region.size.width), rh = int(region.size.height);
        if (x0 < 0 || y0 < 0 || rw <= 0 || rh <= 0 || x0 + rw > width_ || y0 + rh > height_) return false;
        pixels.resize(size_t(rw) * size_t(rh) * 4);
        renderSilkRect(pixels, width_, height_, x0, y0, rw, rh, rw * 4, light_);
        return true;
    }

private:
    int width_, height_;
    bool light_;
    mutable std::atomic<bool> isPicture_ = false;
};

class WallpaperView final : public uiui::View {
public:
    static std::shared_ptr<WallpaperView> create() {
        auto view = std::make_shared<WallpaperView>();
        view->setUserInteractionEnabled(false);
        view->setClipsToBounds(true);
        view->addSubview(view->picture_);
        return view;
    }

protected:
    void layoutSubviews() override {
        const auto bounds = this->bounds();
        const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
        const int width = int(std::lround(bounds.size.width * scale)), height = int(std::lround(bounds.size.height * scale));
        const bool light = traitCollection().userInterfaceStyle != uiui::UserInterfaceStyle::Dark;
        if (width <= 0 || height <= 0) return;
        picture_->setFrame({0, 0, bounds.size.width, bounds.size.height});
        if (width == width_ && height == height_ && (light == light_ || source_->isPicture())) return;
        width_ = width;
        height_ = height;
        light_ = light;
        source_ = std::make_shared<WallpaperSource>(width, height, light);
        picture_->setImage(uiui::Image::fromSource(source_, scale));
    }

    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    std::shared_ptr<uiui::ImageView> picture_ = std::make_shared<uiui::ImageView>();
    std::shared_ptr<const WallpaperSource> source_;
    int width_ = 0, height_ = 0;
    bool light_ = true;
};

} // namespace

void renderSilk(std::span<uint8_t> bgra, int width, int height, int stride, bool light, float shade) {
    renderSilkRect(bgra, width, height, 0, 0, width, height, stride, light, shade);
}

std::string wallpaperFile() {
    const auto file = os_services::envOr("OS_SHELL_WALLPAPER", os_services::paths::configDir() + "/os-shell/wallpaper");
    std::error_code error;
    return file != "silk" && std::filesystem::is_regular_file(file, error) ? file : std::string();
}

std::shared_ptr<const uiui::Image> loadWallpaper() {
    static std::mutex mutex;
    static std::weak_ptr<const uiui::Image> shared;
    static std::string from;
    const auto file = wallpaperFile();
    if (file.empty()) return nullptr;
    const std::lock_guard lock(mutex);
    auto image = file == from ? shared.lock() : nullptr;
    if (!image) {
        image = uiui::Image::fromFile(file);
        shared = image;
        from = file;
    }
    return image;
}

bool renderWallpaper(std::span<uint8_t> bgra, int width, int height, int stride, bool light, float shade) {
    const auto image = loadWallpaper();
    if (!image || !renderCover(*image->source(), bgra, width, height, stride)) {
        renderSilk(bgra, width, height, stride, light, shade);
        return false;
    }
    // Rounded once more, as where black lies over the finished picture
    std::array<uint8_t, 256> shaded;
    for (int value = 0; value < 256; ++value) shaded[size_t(value)] = uint8_t(float(value) * (1 - std::clamp(shade, 0.f, 1.f)) + .5f);
    for (int y = 0; y < height; ++y) {
        uint8_t *out = bgra.data() + size_t(y) * size_t(stride);
        for (int x = 0; x < width; ++x, out += 4) {
            for (int c = 0; c < 3; ++c) out[c] = shaded[out[c]];
            out[3] = 255; // on black, where one can see through it
        }
    }
    return true;
}

// ---- Panel ----

WallpaperPanel::WallpaperPanel(ShellContext &context)
    : context_(context), trimTimer_(context.app.loop(), [this] { trimWhenSettled(); }), light_(context.isLight()) {
    syncOutputs();
}

WallpaperPanel::~WallpaperPanel() {
    shutdown();
}

void WallpaperPanel::scheduleTrim() {
    trimTries_ = 0;
    trimTimer_.start(std::chrono::milliseconds(120));
}

void WallpaperPanel::trimWhenSettled() {
    if (!visible_ || hosts_.empty()) return;
    for (const auto &[name, host] : hosts_) {
        if (!host) continue;
        const auto &surface = host->surface();
        if (!surface.isMapped() || surface.output().hasPendingWork() || host->windowScene()->hasPendingUpdates()) {
            if (trimTries_++ < 25) trimTimer_.start(std::chrono::milliseconds(120));
            return;
        }
    }
    // Wallpaper is static once presented to the compositor; release CPU nativeBitmap_ (9+ MiB) and Vulkan transient caches.
    for (const auto &[name, host] : hosts_) {
        if (!host) continue;
        if (auto *backend = dynamic_cast<uiui::wayland::IprVulkanSurfaceBackend *>(&host->surface().output())) {
            backend->vulkanRenderer().releaseDeviceMemory();
        }
    }
    ::malloc_trim(0);
}

void WallpaperPanel::syncOutputs() {
    const auto outputs = context_.app.outputs();
    std::erase_if(hosts_, [&](const auto &entry) {
        return std::ranges::find(outputs, entry.first, &uiui::wayland::OutputInfo::name) == outputs.end();
    });
    for (const auto &output : outputs) {
        auto &host = hosts_[output.name];
        if (!host) {
            using namespace uiui::wayland;
            host = uiui::LinuxHost::createPanel(
                context_.app,
                {.nameSpace = "os-wallpaper",
                 .output = output.name,
                 .layer = Layer::Background,
                 .anchors = AnchorTop | AnchorBottom | AnchorLeft | AnchorRight,
                 .size = {0, 0},
                 .exclusiveZone = -1,
                 .margins = {},
                 .keyboard = KeyboardInteractivity::None},
                context_.makeBackend(),
                [] {
                    auto controller = std::make_shared<uiui::ViewController>();
                    controller->setView(WallpaperView::create());
                    return controller;
                }
            );
            host->surface().setInputRegion(std::vector<Rect>{});
            host->setAppearance(light_ ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
        }
        // Also one that the compositor closed when its output went away for a moment
        if (visible_) host->show();
    }
    if (visible_ && !hosts_.empty()) scheduleTrim();
}

void WallpaperPanel::setAppearance(bool lightMode) {
    light_ = lightMode;
    for (const auto &[name, host] : hosts_) {
        host->setAppearance(lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
    }
    if (visible_ && !hosts_.empty()) scheduleTrim();
}

void WallpaperPanel::setVisible(bool visible) {
    visible_ = visible;
    trimTimer_.stop();
    for (const auto &[name, host] : hosts_) {
        if (visible) {
            host->show();
        } else {
            host->hide();
            if (auto *backend = dynamic_cast<uiui::wayland::IprVulkanSurfaceBackend *>(&host->surface().output())) {
                backend->vulkanRenderer().releaseDeviceMemory();
            }
        }
    }
    if (visible && !hosts_.empty()) scheduleTrim();
    else ::malloc_trim(0);
}

void WallpaperPanel::shutdown() {
    trimTimer_.stop();
    hosts_.clear();
}

uiui::LinuxHost *WallpaperPanel::host(const std::string &output) const {
    const auto found = output.empty() ? hosts_.begin() : hosts_.find(output);
    return found == hosts_.end() ? nullptr : found->second.get();
}

} // namespace os_shell::core
