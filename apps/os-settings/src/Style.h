// The visual constants of the settings window: ink, type, symbols and the paper it is all set on.
#pragma once

#include "UiUi/Images/Image.h"
#include "UiUi/Text/Font/Font.h"
#include "UiUi/Views/View/View.h"
#include <cstdint>
#include <memory>
#include <string_view>

namespace settings {

using uiui::Color;
using uiui::FontWeight;
using uiui::View;
using Node = std::shared_ptr<View>;
using Picture = std::shared_ptr<const uiui::Image>;

Color rgb(uint32_t value, float alpha = 1);

// Named for what lies under the text, not for a decoration.
struct Theme {
    explicit Theme(bool dark);
    bool dark;
    Color ink, sub, point, ok, wait, danger, paper;
    Color solid, onSolid;     // the one filled action of a page
    Color switchOn;           // the same in both appearances, with the switch's own white knob
    Color track, rest, thumb; // a slider: set part, remaining part, knob
    Color rule;               // one physical pixel, from where the text starts

    Color none() const { return ink.withAlphaComponent(0); }
    Color hover() const { return ink.withAlphaComponent(.05f); }
    Color press() const { return ink.withAlphaComponent(.09f); }
};

// Size, line height, weight. Nothing in the window is set in anything else.
struct Type {
    double size, line;
    FontWeight weight;
};
namespace type {
inline constexpr Type meta{13, 18, FontWeight::Medium};
inline constexpr Type label{14, 20, FontWeight::Medium};
inline constexpr Type strong{14, 20, FontWeight::Semibold};
inline constexpr Type control{15, 22, FontWeight::Medium};
inline constexpr Type chosen{15, 22, FontWeight::Semibold};
inline constexpr Type name{16, 24, FontWeight::Semibold};
inline constexpr Type group{18, 26, FontWeight::Semibold};
inline constexpr Type title{24, 32, FontWeight::Semibold};
inline constexpr Type result{40, 52, FontWeight::Medium};
} // namespace type

uiui::Font font(const Type &type);
void round(const Node &view, double radius);
ipr::Rect frameOf(const View &view);
// An outline two points wide along the inside of `size`, to be tinted
Picture outline(ipr::Size size, double radius, double displayScale);

Picture symbol(std::string_view name, double size = 20);
Picture glasses(); // the one symbol the system's set lacks

// Apricot light above the navigation, leaf shade below it, both settling into paper where the reading starts.
// `column` is the width of the navigation. Drawn once for a size and an appearance.
Picture backdrop(ipr::Size window, double column, bool dark);
} // namespace settings
