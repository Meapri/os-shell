#include "os_shell/core/wallpaper_panel.hpp"

#include "Scene/ImageContent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <thread>
#include <vector>

namespace os_shell::core {
namespace {

using Rgb = std::array<float, 3>; // 0 to 255

struct Pool {
    float x, y, radius; // in widths
    Rgb color;
    float alpha;
};
struct FoldLook {
    Rgb lit, tint;
    float litAlpha, tintAlpha;
};
struct Look {
    Rgb top, bottom;
    std::array<Pool, 4> pools;
    Rgb shadow;
    float shadowAlpha;
    std::array<FoldLook, 4> folds;
    float ambient, edge;
};

// Pearl, sky and a soft lavender-silver
constexpr Look kLight{
    {243, 245, 249},
    {232, 237, 245},
    {{{0.14f, 0.08f, 0.50f, {254, 254, 255}, 0.72f},
      {0.88f, 0.04f, 0.52f, {190, 212, 242}, 0.62f},
      {0.04f, 0.90f, 0.46f, {212, 205, 241}, 0.60f},
      {0.72f, 1.00f, 0.50f, {194, 220, 239}, 0.55f}}},
    {96, 114, 164},
    0.20f,
    {{{{255, 255, 255}, {205, 220, 243}, 0.92f, 0.46f},
      {{255, 255, 255}, {217, 213, 243}, 0.94f, 0.50f},
      {{255, 255, 255}, {203, 222, 240}, 0.94f, 0.48f},
      {{255, 255, 255}, {214, 216, 242}, 0.92f, 0.46f}}},
    0.62f,
    0.95f,
};

// Deep obsidian, indigo and teal
constexpr Look kDark{
    {9, 10, 15},
    {17, 20, 32},
    {{{0.12f, 0.04f, 0.46f, {38, 46, 84}, 0.50f},
      {0.90f, 0.08f, 0.50f, {20, 62, 76}, 0.52f},
      {0.02f, 0.94f, 0.44f, {16, 54, 66}, 0.46f},
      {0.76f, 1.00f, 0.50f, {52, 50, 100}, 0.50f}}},
    {3, 4, 8},
    0.62f,
    {{{{112, 128, 184}, {34, 44, 86}, 0.40f, 0.34f},
      {{104, 156, 172}, {16, 56, 70}, 0.38f, 0.38f},
      {{142, 150, 194}, {42, 46, 94}, 0.38f, 0.38f},
      {{150, 168, 192}, {22, 46, 68}, 0.34f, 0.34f}}},
    0.26f,
    0.32f,
};

// Back to front, in screen heights. The lip runs `from` -> `to`, swayed by a slow wave; `depth` is how far
// the cloth reaches below it, `twist` how much that swells and narrows. `glint` is where along the lip the
// light catches, `reach` how far it spreads.
struct Curve {
    float from, to, sway, phase, depth, twist, glint, reach;
};
constexpr std::array<Curve, 4> kCurves{{
    {0.50f, -0.02f, 0.075f, 0.4f, 0.60f, 0.24f, 0.60f, 0.44f},
    {0.74f, 0.20f, 0.090f, 1.1f, 0.58f, 0.28f, 0.46f, 0.40f},
    {0.90f, 0.50f, 0.085f, 2.0f, 0.60f, 0.26f, 0.74f, 0.42f},
    {1.06f, 0.78f, 0.070f, 2.7f, 0.55f, 0.20f, 0.56f, 0.40f},
}};
constexpr size_t kFolds = kCurves.size();
constexpr float kCastHeight = 0.17f; // shadow a fold casts on the cloth behind it
constexpr float kLipWidth = 1.1f;    // of the hairline of light along each lip, in points at a height of 800

float ramp(float a, float b, float v) {
    const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

float lipAt(const Curve &c, float x) {
    return c.from + (c.to - c.from) * (0.35f * x + 0.65f * x * x * (3 - 2 * x)) + c.sway * std::sin(x * 4.4f + c.phase);
}

float glowAt(const Curve &c, float x, float ambient) {
    const float d = (x - c.glint) / c.reach;
    return ambient + (1 - ambient) * std::exp(-d * d);
}

void over(Rgb &pixel, const Rgb &color, float alpha) {
    for (size_t i = 0; i < 3; ++i) pixel[i] += (color[i] - pixel[i]) * alpha;
}

// What depends only on the column
struct Column {
    float x;
    std::array<float, kFolds> lip, depth, glow, edge, slope;
};

// Everything is mixed in floating point and laid down once: stacking faint 8-bit layers would band.
Rgb shade(const Look &look, const Column &column, float y, float aspect, float lipHalf, float pixel) {
    Rgb out;
    const float blend = std::clamp(0.22f * column.x + 0.78f * y, 0.0f, 1.0f);
    for (size_t i = 0; i < 3; ++i) out[i] = look.top[i] + (look.bottom[i] - look.top[i]) * blend;
    for (const Pool &pool : look.pools) {
        const float dx = (column.x - pool.x) / pool.radius, dy = (y - pool.y) * aspect / pool.radius;
        const float q = 1 - dx * dx - dy * dy;
        if (q > 0) over(out, pool.color, pool.alpha * q * q);
    }
    for (size_t i = 0; i < kFolds; ++i) {
        const float below = y - column.lip[i];
        if (below < 0) {
            const float u = 1 + below / kCastHeight;
            if (u > 0) over(out, look.shadow, look.shadowAlpha * std::min(1.0f, u * u * u));
        } else {
            const FoldLook &fold = look.folds[i];
            const float d = below / column.depth[i];
            over(out, fold.tint, fold.tintAlpha * ramp(0, 0.30f, d) * (1 - ramp(0.34f, 1.15f, d)));
            const float fall = 1 - ramp(-0.12f, 0.50f, d);
            over(out, fold.lit, fold.litAlpha * column.glow[i] * fall * fall);
        }
        // The hairline, antialiased across the lip
        const float distance = std::abs(below) * column.slope[i];
        const float coverage = std::clamp((lipHalf - distance) / pixel + 0.5f, 0.0f, 1.0f);
        if (coverage > 0) over(out, {255, 255, 255}, column.edge[i] * coverage);
    }
    return out;
}

// Half a step of noise breaks up the last 8-bit steps of the gradients. Fixed, so the same size always gives
// the same picture.
float dither(uint32_t x, uint32_t y) {
    uint32_t h = x * 0x9E3779B1u ^ y * 0x85EBCA77u;
    h = (h ^ (h >> 15)) * 0xC2B2AE3Du;
    return float((h ^ (h >> 13)) & 0xffff) / 65536.0f;
}

// Paints on demand: keeping 9 MB of pixels beside the ones on the GPU would be for nothing.
class SilkSource final : public ipr::ImageSource {
public:
    SilkSource(int width, int height, bool light) : width_(width), height_(height), light_(light) {}

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool isOpaque() const override { return true; }

    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(width_) || height < size_t(height_)) return false;
        pixels.assign(width * height * 4, 0);
        renderSilk(pixels, width_, height_, int(width * 4), light_);
        return true;
    }

private:
    int width_, height_;
    bool light_;
};

class SilkView final : public uiui::View {
public:
    static std::shared_ptr<SilkView> create() {
        auto view = std::make_shared<SilkView>();
        view->setUserInteractionEnabled(false);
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
        if (width == width_ && height == height_ && light == light_) return;
        width_ = width;
        height_ = height;
        light_ = light;
        picture_->setImage(uiui::Image::fromSource(std::make_shared<SilkSource>(width, height, light), scale));
    }

    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    std::shared_ptr<uiui::ImageView> picture_ = std::make_shared<uiui::ImageView>();
    int width_ = 0, height_ = 0;
    bool light_ = true;
};

} // namespace

void renderSilk(std::span<uint8_t> bgra, int width, int height, int stride, bool light) {
    if (width <= 0 || height <= 0 || stride < width * 4 || bgra.size() < size_t(stride) * size_t(height - 1) + size_t(width) * 4)
        return;
    const Look &look = light ? kLight : kDark;
    const float w = float(width), h = float(height), aspect = h / w;
    const float pixel = 1 / h, lipHalf = kLipWidth / 800 / 2;

    std::vector<Column> columns(static_cast<size_t>(width));
    for (int px = 0; px < width; ++px) {
        Column &column = columns[size_t(px)];
        const float x = column.x = (float(px) + 0.5f) / w;
        for (size_t i = 0; i < kFolds; ++i) {
            const Curve &c = kCurves[i];
            column.lip[i] = lipAt(c, x);
            column.depth[i] = c.depth * (1 + c.twist * std::sin(x * 5.2f + c.phase * 1.7f));
            column.glow[i] = glowAt(c, x, look.ambient);
            column.edge[i] = look.edge * glowAt(c, x, 0.08f);
            const float rise = (lipAt(c, x + 0.5f / w) - lipAt(c, x - 0.5f / w)) * h; // pixels per pixel
            column.slope[i] = 1 / std::sqrt(1 + rise * rise);
        }
    }
    const auto paint = [&](int from, int to) {
        for (int py = from; py < to; ++py) {
            uint8_t *out = bgra.data() + size_t(py) * size_t(stride);
            const float y = (float(py) + 0.5f) / h;
            for (int px = 0; px < width; ++px, out += 4) {
                const Rgb color = shade(look, columns[size_t(px)], y, aspect, lipHalf, pixel);
                const float noise = dither(uint32_t(px), uint32_t(py));
                out[0] = uint8_t(std::clamp(color[2] + noise, 0.0f, 255.0f));
                out[1] = uint8_t(std::clamp(color[1] + noise, 0.0f, 255.0f));
                out[2] = uint8_t(std::clamp(color[0] + noise, 0.0f, 255.0f));
                out[3] = 255;
            }
        }
    };
    // A theme switch must not hold up the shell's one thread for a tenth of a second. The helpers are gone
    // when this returns.
    const int parts = std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 6);
    std::vector<std::jthread> helpers;
    for (int part = 1; part < parts; ++part) {
        helpers.emplace_back(paint, height * part / parts, height * (part + 1) / parts);
    }
    paint(0, height / parts);
}

// ---- Panel ----

WallpaperPanel::WallpaperPanel(ShellContext &context) : context_(context), light_(context.isLight()) {
    syncOutputs();
}

WallpaperPanel::~WallpaperPanel() {
    shutdown();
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
                    controller->setView(SilkView::create());
                    return controller;
                }
            );
            host->surface().setInputRegion(std::vector<Rect>{});
            host->setAppearance(light_ ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
        }
        // Also one that the compositor closed when its output went away for a moment
        if (visible_) host->show();
    }
}

void WallpaperPanel::setAppearance(bool lightMode) {
    light_ = lightMode;
    for (const auto &[name, host] : hosts_) {
        host->setAppearance(lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
    }
}

void WallpaperPanel::setVisible(bool visible) {
    visible_ = visible;
    for (const auto &[name, host] : hosts_) visible ? host->show() : host->hide();
}

void WallpaperPanel::shutdown() {
    hosts_.clear();
}

uiui::LinuxHost *WallpaperPanel::host(const std::string &output) const {
    const auto found = output.empty() ? hosts_.begin() : hosts_.find(output);
    return found == hosts_.end() ? nullptr : found->second.get();
}

} // namespace os_shell::core
