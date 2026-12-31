// The visual constants of the settings window: greys, type and symbols. There is no hue anywhere in it.
#pragma once

#include "UiUi/Images/Image.h"
#include "UiUi/Text/Font/Font.h"
#include "UiUi/Views/View/View.h"
#include <memory>
#include <string_view>

namespace settings {

using uiui::Color;
using uiui::FontWeight;
using uiui::View;
using Node = std::shared_ptr<View>;
using Picture = std::shared_ptr<const uiui::Image>;

// Ink on opaque grey. Standard has the light greys of iOS without their blue, Dark the ones of the dark shell.
struct Theme {
    explicit Theme(bool dark);
    bool dark;
    Color ink, sub, faint;        // writing and signs; what stands under them; what cannot be used now
    Color canvas, side, card;     // the window, its sidebar, and what a group of settings lies on
    Color rule;                   // between two rows, and between the sidebar and the page
    Color part;                   // the set part of a slider or a bar. Knobs are always white
    Color on;                     // a switch that is on: opaque, since the SDK draws its off state under it
    Color rest;                   // the part that is not
    Color well, pill;             // of a segmented control: what the choices lie in, and the one that is chosen
    Color chosen;                 // the section that is open
    Color fill, hover, press;     // a button at rest, under the pointer and held down
    Color solid, onSolid;         // the one filled action of a sheet or a card

    Color none() const { return ink.withAlphaComponent(0); }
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
inline constexpr Type section{14.5, 20, FontWeight::Medium};
inline constexpr Type control{15, 22, FontWeight::Medium};
inline constexpr Type name{16, 24, FontWeight::Semibold};
inline constexpr Type sheet{18, 26, FontWeight::Bold};
inline constexpr Type side{20, 28, FontWeight::Bold};
inline constexpr Type title{26, 34, FontWeight::Bold};
} // namespace type

uiui::Font font(const Type &type);
void round(const Node &view, double radius);
ipr::Rect frameOf(const View &view);
// An outline two points wide along the inside of `size`, to be tinted
Picture outline(ipr::Size size, double radius, double displayScale);

enum class WindowGlyph { Minimize, Maximize, Restore, Close };
Picture symbol(std::string_view name, double size = 20);
Picture windowGlyph(WindowGlyph kind, double displayScale = 1.5);
Picture glasses(); // the one symbol the system's set lacks
Picture brackets(); // around a face the camera has found
} // namespace settings
