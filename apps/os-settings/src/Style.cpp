#include "Style.h"
#include "Scene/ImageContent.h"
#include "UiUiLinux/LinuxImages.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <string>
#include <utility>

namespace settings {
Color rgb(uint32_t value, float alpha) {
    return {float(value >> 16 & 255) / 255, float(value >> 8 & 255) / 255, float(value & 255) / 255, alpha};
}

Theme::Theme(bool dark) : dark(dark) {
    ink = rgb(dark ? 0xFFF9F1 : 0x201B18);
    sub = rgb(dark ? 0xE9DBCD : 0x483C35);
    point = rgb(dark ? 0xFFC297 : 0x8D3C1C);
    ok = rgb(dark ? 0xB8DCC0 : 0x285740);
    wait = rgb(dark ? 0xF5D08D : 0x744A07);
    danger = rgb(dark ? 0xFFBDBB : 0x942E39);
    paper = rgb(dark ? 0x211E1A : 0xFCF7EE);
    solid = rgb(dark ? 0xFFC297 : 0xBA4B21);
    onSolid = rgb(dark ? 0x201B18 : 0xFFFFFF);
    switchOn = rgb(0xBA4B21);
    track = rgb(dark ? 0xE7B189 : 0x553528);
    rest = ink.withAlphaComponent(.19f);
    thumb = rgb(dark ? 0x201B18 : 0xFFFFFF);
    rule = ink.withAlphaComponent(.16f);
}

uiui::Font font(const Type &type) {
    // The real face of each weight. 14 pt of the system font is Medium here whatever weight it is asked for.
    static std::map<std::pair<double, FontWeight>, uiui::Font> fonts;
    const auto key = std::pair{type.size, type.weight};
    if (auto found = fonts.find(key); found != fonts.end()) return found->second;
    const char *face = type.weight == FontWeight::Semibold ? "Pretendard-SemiBold" : "Pretendard-Medium";
    const auto named = uiui::Font::named(face, type.size);
    return fonts.emplace(key, named ? *named : uiui::Font::systemFont(type.size, type.weight)).first->second;
}

void round(const Node &view, double radius) {
    view->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    view->layer()->setCornerRadius(radius);
}

ipr::Rect frameOf(const View &view) {
    const auto size = view.bounds().size;
    const auto center = view.center();
    return {center.x - size.width / 2, center.y - size.height / 2, size.width, size.height};
}

Picture outline(ipr::Size size, double radius, double displayScale) {
    const auto n = [](double value) { return std::to_string(value); };
    const std::string svg = "<svg xmlns='http://www.w3.org/2000/svg' width='" + n(size.width) + "' height='" +
                            n(size.height) + "'><rect x='1' y='1' width='" + n(size.width - 2) + "' height='" +
                            n(size.height - 2) + "' rx='" + n(radius - 1) + "' fill='none' stroke='#fff' stroke-width='2'/></svg>";
    auto drawn = uiui::svgImage({reinterpret_cast<const uint8_t *>(svg.data()), svg.size()}, size, displayScale);
    return drawn ? drawn->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : drawn;
}

Picture symbol(std::string_view name, double size) {
    static std::map<std::pair<std::string, double>, Picture> cache;
    const auto key = std::pair{std::string(name), size};
    if (auto found = cache.find(key); found != cache.end()) return found->second;
    auto image = uiui::Image::systemNamed(
        name, uiui::ImageSymbolConfiguration::withPointSize(size, uiui::ImageSymbolWeight::Medium));
    if (image) image = image->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate);
    return cache.emplace(key, image).first->second;
}

Picture glasses() {
    static const Picture image = [] {
        constexpr std::string_view svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="20" height="20">
<g fill="none" stroke="#fff" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round">
<path d="M1.8 10.4 4 5.2q.4-1 1.4-1M18.2 10.4 16 5.2q-.4-1-1.4-1M8.3 11.2q1.7-1.3 3.4 0"/>
<rect x="1.7" y="9" width="6.8" height="5.8" rx="2.6"/><rect x="11.5" y="9" width="6.8" height="5.8" rx="2.6"/>
</g></svg>)svg";
        auto drawn = uiui::svgImage({reinterpret_cast<const uint8_t *>(svg.data()), svg.size()}, {20, 20}, 2);
        return drawn ? drawn->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : drawn;
    }();
    return image;
}

namespace {
using Linear = std::array<double, 3>;

Linear linear(uint32_t value) {
    const auto channel = [](uint32_t byte) {
        const double c = double(byte & 255) / 255;
        return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4);
    };
    return {channel(value >> 16), channel(value >> 8), channel(value)};
}

uint8_t encoded(double value) {
    const double c = value <= .0031308 ? value * 12.92 : 1.055 * std::pow(value, 1 / 2.4) - .055;
    return uint8_t(std::lround(std::clamp(c, 0., 1.) * 255));
}

double smooth(double t) {
    t = std::clamp(t, 0., 1.);
    return t * t * (3 - 2 * t);
}

// Mixed in linear light. A quarter of the window's points is plenty: it has no edge anywhere.
class Paper final : public ipr::ImageSource {
    public:
    Paper(ipr::Size window, double column, bool dark) : window_(window), reach_(column + 80), dark_(dark) {}
    ipr::Size pixelSize() const override {
        return {std::ceil(window_.width / 4), std::ceil(window_.height / 4)};
    }
    bool isOpaque() const override { return true; }
    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        const auto top = linear(dark_ ? 0x49352A : 0xF2D3A7), bottom = linear(dark_ ? 0x233F38 : 0xC9DFD2);
        const auto paper = linear(dark_ ? 0x211E1A : 0xFCF7EE);
        pixels.resize(width * height * 4);
        auto *out = pixels.data();
        for (size_t row = 0; row < height; ++row) {
            const double v = smooth((double(row) + .5) / double(height));
            for (size_t column = 0; column < width; ++column, out += 4) {
                const double u = smooth((double(column) + .5) / double(width) * window_.width / reach_);
                for (size_t c = 0; c < 3; ++c) {
                    const double edge = top[c] + (bottom[c] - top[c]) * v;
                    out[2 - c] = encoded(edge + (paper[c] - edge) * u); // BGRA
                }
                out[3] = 255;
            }
        }
        return true;
    }

    private:
    ipr::Size window_;
    double reach_;
    bool dark_;
};
} // namespace

Picture backdrop(ipr::Size window, double column, bool dark) {
    return uiui::Image::fromSource(std::make_shared<Paper>(window, column, dark));
}
} // namespace settings
