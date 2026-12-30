// The writing and the symbols of the lock screen: the system's font, without any hue. On the wallpaper itself they are white and
// cast a wide, soft shadow. On Regular glass they are white in dark and black in light, as the glass is.
#pragma once

#include "UiUi/Colors/Color.h"
#include "UiUi/Text/Font/Font.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"

#include <memory>
#include <string_view>

namespace os_lock {

enum class Surface { Wallpaper, Glass };

uiui::Color inkOn(Surface surface);
// Behind the one thing to do, or to confirm, and the ink on it
uiui::Color filled();
uiui::Color inkOnFilled();

std::shared_ptr<const uiui::Image> symbol(std::string_view name, double size);

void castShadow(uiui::View &view);

class Caption final : public uiui::Label {
public:
    Caption(Surface surface, double size, uiui::FontWeight weight, uiui::TextAlignment alignment = uiui::TextAlignment::Center);
    void assemble();

private:
    const Surface surface_;
    const double size_;
    const uiui::FontWeight weight_;
    const uiui::TextAlignment alignment_;
};

// A symbol lying on the wallpaper
class Glyph final : public uiui::ImageView {
public:
    Glyph(std::string_view name, double size) : name_(name), size_(size) {}
    void assemble();
    void setSymbol(std::string_view name);

private:
    std::string name_;
    const double size_;
};

} // namespace os_lock
