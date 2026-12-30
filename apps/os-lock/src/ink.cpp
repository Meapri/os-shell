#include "ink.hpp"

namespace os_lock {
namespace {

uiui::Color byAppearance(double darkWhite, double darkAlpha, double lightWhite, double lightAlpha) {
    return uiui::Color::dynamic([=](const uiui::TraitCollection &traits) {
        const bool dark = traits.userInterfaceStyle == uiui::UserInterfaceStyle::Dark;
        return uiui::Color::withWhite(float(dark ? darkWhite : lightWhite)).withAlphaComponent(float(dark ? darkAlpha : lightAlpha));
    });
}

} // namespace

uiui::Color inkOn(Surface surface) {
    return surface == Surface::Glass ? byAppearance(1, 1, 0, .70) : uiui::Color::white();
}

uiui::Color filled() { return byAppearance(1, .70, 0, .70); }
uiui::Color inkOnFilled() { return byAppearance(.07, 1, .96, 1); }

std::shared_ptr<const uiui::Image> symbol(std::string_view name, double size) {
    const auto image = uiui::Image::systemNamed(
        name, uiui::ImageSymbolConfiguration::withPointSize(size, uiui::ImageSymbolWeight::Semibold));
    return image ? image->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : nullptr;
}

void castShadow(uiui::View &view) {
    const auto &layer = view.layer();
    layer->setShadowColor({0, 0, 0, 1});
    layer->setShadowOpacity(.45f);
    layer->setShadowRadius(6);
    layer->setShadowOffset({0, 1});
}

Caption::Caption(Surface surface, double size, uiui::FontWeight weight, uiui::TextAlignment alignment)
    : surface_(surface), size_(size), weight_(weight), alignment_(alignment) {}

void Caption::assemble() {
    setFont(uiui::Font::systemFont(size_, weight_));
    setTextColor(inkOn(surface_));
    setTextAlignment(alignment_);
    setUserInteractionEnabled(false);
    if (surface_ == Surface::Wallpaper) castShadow(*this);
}

void Glyph::assemble() {
    setContentGravity(ipr::ContentGravity::Center);
    setTintColor(inkOn(Surface::Wallpaper));
    setUserInteractionEnabled(false);
    setImage(symbol(name_, size_));
    castShadow(*this);
}

void Glyph::setSymbol(std::string_view name) {
    if (name_ == name) return;
    name_ = name;
    setImage(symbol(name, size_));
}

} // namespace os_lock
