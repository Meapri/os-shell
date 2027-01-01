// What the titlebar looks like and where its buttons are. No compositor in here, so it can be tested alone.
#pragma once

#include <cairo/cairo.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace titlebar {

// Logical pixels. The same places as in GTK 4 and Qt's Adwaita titlebar.
constexpr int kHeight = 38;
constexpr double kButton = 24, kGlyph = 16, kPitch = 37, kMargin = 12;
constexpr double kBlock = 2 * kMargin + kButton + 2 * kPitch; // the end of the bar that holds the buttons

enum class Button : uint8_t { none, minimize, maximize, close };

struct Color {
    double r = 0, g = 0, b = 0;
    bool operator==(const Color &) const = default;
};
std::optional<Color> parseColor(const std::string &hex); // "#rrggbb"

struct Look {
    Color background{0.98, 0.98, 0.98}, foreground{0.035, 0.035, 0.043};
    std::string font = "sans-serif";
    bool left = false; // buttons on the left, close outermost
    bool operator==(const Look &) const = default;
};

struct State {
    bool focused = false, maximized = false;
    Button hovered = Button::none, pressed = Button::none;
    bool operator==(const State &) const = default;
};

// Mouse buttons whose press a titlebar took. Only their releases are its own: all others belong to the app, wherever
// they happen, or it would go on selecting text with no button down.
struct Taken {
    std::vector<uint32_t> held;
    void take(uint32_t button) { forget(button), held.push_back(button); }
    bool forget(uint32_t button) { return std::erase(held, button) > 0; } // false: it was not taken
};

double center(Button button, double width, bool left);              // x of a button's center
bool fits(Button button, double width);                             // a bar this narrow has no room for the others
Button buttonAt(double x, double y, double width, bool left);       // the full height counts, as it does in GTK
std::optional<double> titleWidth(double width);                     // room for a centered title, if there is any

// Transparent pictures in device pixels, for a bar whose background is already there. The caller destroys them.
// kHeight high, and kBlock wide or as wide as the bar if that is less
cairo_surface_t *drawButtons(const Look &look, const State &state, double scale, double width = kBlock);
cairo_surface_t *drawTitle(const Look &look, const std::string &title, bool focused, double width, double scale);

} // namespace titlebar
