#include "Style.h"
#include "os_shell/accent.hpp"
#include "os_shell/compact.hpp"
#include "UiUiLinux/LinuxImages.h"
#include <map>
#include <string>
#include <utility>

namespace settings {
Theme::Theme(bool dark) : dark(dark) {
    const auto black = [](float alpha) { return Color::withWhite(0, alpha); };
    const auto white = [](float alpha) { return Color::withWhite(1, alpha); };
    ink = dark ? white(1) : black(.70f);
    sub = dark ? white(.86f) : black(.70f);
    faint = dark ? white(.62f) : black(.58f);
    canvas = Color::withWhite(dark ? .062f : .95f);
    side = Color::withWhite(dark ? .085f : .95f);
    card = Color::withWhite(dark ? .115f : 1);
    rule = dark ? white(.12f) : black(.14f);
    part = dark ? white(.5f) : os_shell::accent::lightPart(.76f);
    on = dark ? Color::withWhite(.5f) : os_shell::accent::lightSwitchOn(.76f);
    rest = dark ? white(.16f) : black(.1f);
    well = dark ? white(.09f) : black(.06f);
    pill = dark ? white(.22f) : white(1);
    chosen = dark ? white(.13f) : os_shell::accent::lightChosen(.15f);
    fill = dark ? white(.12f) : black(.07f);
    hover = dark ? white(.17f) : black(.11f);
    press = dark ? white(.23f) : black(.16f);
    solid = dark ? white(.92f) : os_shell::accent::lightSolid(.86f);
    onSolid = Color::withWhite(dark ? .07f : 1);
}

uiui::Font font(const Type &type) {
    // The real face of each weight. 14 pt of the system font is Medium here whatever weight it is asked for.
    static std::map<std::pair<double, FontWeight>, uiui::Font> fonts;
    const auto key = std::pair{type.size, type.weight};
    if (auto found = fonts.find(key); found != fonts.end()) return found->second;
    const char *face = type.weight == FontWeight::Bold ? "Pretendard-Bold" :
                       type.weight == FontWeight::Semibold ? "Pretendard-SemiBold" : "Pretendard-Medium";
    const auto named = uiui::Font::named(face, type.size);
    return fonts.emplace(key, named ? *named : uiui::Font::systemFont(type.size, type.weight)).first->second;
}

void round(const Node &view, double radius) {
    auto layer = view->layer();
    if (layer->cornerCurve() != ipr::CornerCurve::Continuous) layer->setCornerCurve(ipr::CornerCurve::Continuous);
    if (layer->cornerRadius() != radius) layer->setCornerRadius(radius);
}

double scaleOf(const View &view) {
    return dynamic_cast<const os_shell::CompactSlider *>(&view) ? os_shell::kCompact : 1;
}

ipr::Rect frameOf(const View &view) {
    const auto size = view.bounds().size;
    const auto center = view.center();
    const double w = size.width * scaleOf(view), h = size.height * scaleOf(view);
    return {center.x - w / 2, center.y - h / 2, w, h};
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
    struct KeyLess {
        using is_transparent = void;
        bool operator()(const std::pair<std::string, double> &a, const std::pair<std::string, double> &b) const {
            return a.first != b.first ? a.first < b.first : a.second < b.second;
        }
        bool operator()(const std::pair<std::string, double> &a, const std::pair<std::string_view, double> &b) const {
            return a.first != b.first ? a.first < b.first : a.second < b.second;
        }
        bool operator()(const std::pair<std::string_view, double> &a, const std::pair<std::string, double> &b) const {
            return a.first != b.first ? a.first < b.first : a.second < b.second;
        }
    };
    static std::map<std::pair<std::string, double>, Picture, KeyLess> cache;
    if (auto found = cache.find(std::pair{name, size}); found != cache.end()) return found->second;
    auto image = uiui::Image::systemNamed(
        name, uiui::ImageSymbolConfiguration::withPointSize(size, uiui::ImageSymbolWeight::Medium));
    if (image) image = image->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate);
    return cache.emplace(std::pair{std::string(name), size}, image).first->second;
}

Picture windowGlyph(WindowGlyph kind, double displayScale) {
    static std::map<std::pair<WindowGlyph, int>, Picture> cache;
    const double scale = displayScale > 0 ? displayScale : 1.5;
    const auto key = std::pair{kind, int(scale * 100 + .5)};
    if (auto found = cache.find(key); found != cache.end()) return found->second;
    std::string_view body;
    switch (kind) {
    case WindowGlyph::Minimize:
        body = R"(<rect x="4" y="10" width="8" height="2" fill="#fff"/>)";
        break;
    case WindowGlyph::Maximize:
        body = R"(<path d="M4 4h8v8H4zM6 6v4h4V6z" fill="#fff" fill-rule="evenodd"/>)";
        break;
    case WindowGlyph::Restore:
        body = R"(<path d="M5 5h6v6H5zM7 7v2h2V7z" fill="#fff" fill-rule="evenodd"/>)";
        break;
    case WindowGlyph::Close:
        body = R"svg(<defs><clipPath id="c"><rect x="4" y="4" width="8" height="8"/></clipPath></defs>)svg"
               R"svg(<g clip-path="url(#c)" stroke="#fff" stroke-width="2"><line x1="3" y1="3" x2="13" y2="13"/><line x1="13" y1="3" x2="3" y2="13"/></g>)svg";
        break;
    }
    const std::string svg = std::string(R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">)") +
                            std::string(body) + "</svg>";
    auto drawn = uiui::svgImage({reinterpret_cast<const uint8_t *>(svg.data()), svg.size()}, {16, 16}, scale);
    if (drawn) drawn = drawn->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate);
    return cache.emplace(key, drawn).first->second;
}

Picture brackets() {
    static const Picture image = [] {
        constexpr std::string_view svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="200" height="200">
<path d="M2 48V34Q2 2 34 2H48M152 2H166Q198 2 198 34V48M198 152V166Q198 198 166 198H152M48 198H34Q2 198 2 166V152"
 fill="none" stroke="#fff" stroke-width="3.5" stroke-linecap="round"/></svg>)svg";
        auto drawn = uiui::svgImage({reinterpret_cast<const uint8_t *>(svg.data()), svg.size()}, {200, 200}, 2);
        return drawn ? drawn->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : drawn;
    }();
    return image;
}

Picture glasses() {
    static const Picture image = [] {
        constexpr std::string_view svg = R"svg(<svg xmlns="http://www.w3.org/2000/svg" width="18" height="18" viewBox="0 0 20 20">
<g fill="none" stroke="#fff" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round">
<path d="M1.8 10.4 4 5.2q.4-1 1.4-1M18.2 10.4 16 5.2q-.4-1-1.4-1M8.3 11.2q1.7-1.3 3.4 0"/>
<rect x="1.7" y="9" width="6.8" height="5.8" rx="2.6"/><rect x="11.5" y="9" width="6.8" height="5.8" rx="2.6"/>
</g></svg>)svg";
        auto drawn = uiui::svgImage({reinterpret_cast<const uint8_t *>(svg.data()), svg.size()}, {18, 18}, 2);
        return drawn ? drawn->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : drawn;
    }();
    return image;
}
} // namespace settings
