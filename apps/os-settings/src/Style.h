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
inline constexpr Type meta{11.5, 16, FontWeight::Medium};
inline constexpr Type label{12.5, 18, FontWeight::Medium};
inline constexpr Type strong{12.5, 18, FontWeight::Semibold};
inline constexpr Type section{13, 18, FontWeight::Medium};
inline constexpr Type control{13, 19, FontWeight::Medium};
inline constexpr Type name{14, 21, FontWeight::Semibold};
inline constexpr Type sheet{16, 22, FontWeight::Bold};
inline constexpr Type side{17, 24, FontWeight::Bold};
inline constexpr Type title{21, 28, FontWeight::Bold};
} // namespace type

uiui::Font font(const Type &type);
void round(const Node &view, double radius);
double scaleOf(const View &view); // of what is in it, as it is seen
ipr::Rect frameOf(const View &view);
// An outline two points wide along the inside of `size`, to be tinted
Picture outline(ipr::Size size, double radius, double displayScale);

enum class WindowGlyph { Minimize, Maximize, Restore, Close };
Picture symbol(std::string_view name, double size = 20);
Picture windowGlyph(WindowGlyph kind, double displayScale = 1.5);
Picture glasses(); // the one symbol the system's set lacks
Picture brackets(); // around a face the camera has found
} // namespace settings
