#include "titlebar.hpp"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace titlebar {
namespace {

double fromEdge(Button button) { // of the bar, to the button's center
    return kMargin + kButton / 2 + kPitch * (button == Button::close ? 0 : button == Button::maximize ? 1 : 2);
}

int device(double logical, double scale) { return static_cast<int>(std::lround(logical * scale)); }

void glyph(cairo_t *cr, Button button, bool maximized) { // Adwaita's symbolic icons, on their 16 pixel grid
    const auto frame = [cr](double from, double size) {
        cairo_rectangle(cr, from, from, size, size);
        cairo_rectangle(cr, from + 2, from + 2, size - 4, size - 4);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_fill(cr);
    };
    switch (button) {
    case Button::minimize:
        cairo_rectangle(cr, 4, 10, 8, 2);
        cairo_fill(cr);
        break;
    case Button::maximize: maximized ? frame(5, 6) : frame(4, 8); break;
    case Button::close:
        cairo_rectangle(cr, 4, 4, 8, 8);
        cairo_clip(cr);
        cairo_set_line_width(cr, 2);
        cairo_move_to(cr, 3, 3);
        cairo_line_to(cr, 13, 13);
        cairo_move_to(cr, 13, 3);
        cairo_line_to(cr, 3, 13);
        cairo_push_group(cr); // the crossing is painted once, or it would be darker while the window is dimmed
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_stroke(cr);
        cairo_pop_group_to_source(cr);
        cairo_paint(cr);
        break;
    case Button::none: break;
    }
}

} // namespace

std::optional<Color> parseColor(const std::string &hex) {
    if (hex.size() != 7 || hex[0] != '#' || hex.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return {};
    const auto channel = [&](int at) { return std::stoi(hex.substr(at, 2), nullptr, 16) / 255.0; };
    return Color{channel(1), channel(3), channel(5)};
}

double center(Button button, double width, bool left) {
    const double x = fromEdge(button);
    return left ? x : width - x;
}

bool fits(Button button, double width) { return button != Button::none && fromEdge(button) + kButton / 2 <= width; }

Button buttonAt(double x, double y, double width, bool left) {
    if (y < 0 || y >= kHeight || x < 0 || x >= width) return Button::none;
    for (const auto button : {Button::close, Button::maximize, Button::minimize})
        if (fits(button, width) && std::abs(x - center(button, width, left)) <= kPitch / 2) return button;
    // The corner past the outermost button is its own too
    const double out = left ? x : width - x;
    return out < kMargin && fits(Button::close, width) ? Button::close : Button::none;
}

std::optional<double> titleWidth(double width) {
    const double room = width - 2 * kBlock;
    return room >= 24 ? std::optional(room) : std::nullopt;
}

cairo_surface_t *drawButtons(const Look &look, const State &state, double scale, double width) {
    const double block = std::clamp(width, 1.0, kBlock);
    auto *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, std::max(device(block, scale), 1), device(kHeight, scale));
    auto *cr = cairo_create(surface);
    const auto &[r, g, b] = look.foreground;
    const double dim = state.focused ? 1 : 0.5;
    for (const auto button : {Button::minimize, Button::maximize, Button::close}) {
        if (!fits(button, block)) continue;
        const double x = std::round((center(button, block, look.left) - kGlyph / 2) * scale);
        const double y = std::round((kHeight - kGlyph) / 2 * scale); // whole pixels keep the glyphs sharp
        const double ground = state.pressed == button && state.hovered == button ? 0.30 : state.hovered == button ? 0.15 : 0.10;
        const double half = kGlyph * scale / 2;
        cairo_set_source_rgba(cr, r, g, b, ground * dim);
        cairo_arc(cr, x + half, y + half, kButton * scale / 2, 0, 2 * std::numbers::pi);
        cairo_fill(cr);
        cairo_save(cr);
        cairo_translate(cr, x, y);
        cairo_scale(cr, scale, scale);
        cairo_set_source_rgba(cr, r, g, b, dim);
        glyph(cr, button, state.maximized);
        cairo_restore(cr);
    }
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    return surface;
}

cairo_surface_t *drawTitle(const Look &look, const std::string &title, bool focused, double width, double scale) {
    auto *context = pango_font_map_create_context(pango_cairo_font_map_get_default());
    auto *layout = pango_layout_new(context);
    g_object_unref(context);
    auto *font = pango_font_description_from_string(look.font.c_str());
    pango_font_description_set_weight(font, PANGO_WEIGHT_BOLD);
    pango_font_description_set_absolute_size(font, 11.0 * 96 / 72 * scale * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    pango_layout_set_single_paragraph_mode(layout, true); // a title with line breaks stays one line
    // More than fits on any screen, but X11 programs can set a megabyte, and laying that out takes a quarter of a second
    size_t size = std::min<size_t>(title.size(), 2048);
    while (size && size < title.size() && (title[size] & 0xC0) == 0x80) --size; // not through the middle of a character
    pango_layout_set_text(layout, title.c_str(), static_cast<int>(size));
    pango_layout_set_width(layout, static_cast<int>(width * scale) * PANGO_SCALE);
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    int w = 0, h = 0;
    pango_layout_get_pixel_size(layout, &w, &h);
    auto *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, std::max(w, 1), std::max(h, 1));
    auto *cr = cairo_create(surface);
    cairo_set_source_rgba(cr, look.foreground.r, look.foreground.g, look.foreground.b, focused ? 1 : 0.5);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    return surface;
}

} // namespace titlebar
