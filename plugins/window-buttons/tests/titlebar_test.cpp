#include "../titlebar.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace titlebar;
static int failed = 0;
#define CHECK(what) ((what) ? void() : (void)(++failed, std::printf("FAIL %d: %s\n", __LINE__, #what)))

static uint32_t pixel(cairo_surface_t *s, int x, int y) {
    uint32_t p;
    std::memcpy(&p, cairo_image_surface_get_data(s) + y * cairo_image_surface_get_stride(s) + x * 4, 4);
    return p;
}

int main() {
    // Buttons: close is outermost on both sides, minimize innermost
    CHECK(center(Button::close, 800, false) == 776 && center(Button::maximize, 800, false) == 739 && center(Button::minimize, 800, false) == 702);
    CHECK(center(Button::close, 800, true) == 24 && center(Button::minimize, 800, true) == 98);
    for (const bool left : {false, true})
        for (const auto b : {Button::minimize, Button::maximize, Button::close}) CHECK(buttonAt(center(b, 800, left), 19, 800, left) == b);
    CHECK(buttonAt(799.5, 0, 800, false) == Button::close); // a flick into the screen corner
    CHECK(buttonAt(0, 0, 800, true) == Button::close);
    CHECK(buttonAt(400, 19, 800, false) == Button::none);
    CHECK(buttonAt(776, 38, 800, false) == Button::none && buttonAt(776, -1, 800, false) == Button::none);
    CHECK(buttonAt(24, 19, 800, false) == Button::none);
    CHECK(!titleWidth(260) && *titleWidth(800) == 800 - 2 * kBlock);

    CHECK(parseColor("#ffffff") == (Color{1, 1, 1}) && parseColor("#000000") == (Color{0, 0, 0}));
    CHECK(!parseColor("") && !parseColor("ffffff") && !parseColor("#fff") && !parseColor("#gggggg") && !parseColor("#12345"));

    Look look;
    look.foreground = {0, 0, 0};
    for (const double scale : {1.0, 1.5, 2.0}) {
        auto *s = drawButtons(look, {.focused = true}, scale);
        CHECK(cairo_image_surface_get_width(s) == std::lround(kBlock * scale) && cairo_image_surface_get_height(s) == std::lround(kHeight * scale));
        // The minimize line is sharp: full ink in its rows and only the ground above and below them
        const int x = std::lround(center(Button::minimize, kBlock, false) * scale);
        int solid = 0, half = 0;
        for (int y = 0; y < cairo_image_surface_get_height(s); ++y) {
            const auto alpha = pixel(s, x, y) >> 24;
            solid += alpha == 255;
            half += alpha > 60 && alpha < 255;
        }
        CHECK(solid == std::lround(2 * scale) && half == 0);
        CHECK(pixel(s, 1, 1) == 0); // nothing outside the buttons
        cairo_surface_destroy(s);
    }
    // Dimmed without focus, darker under the cursor, a different picture when maximized
    const auto ink = [&](State state, Button at) {
        auto *s = drawButtons(look, state, 2);
        const auto a = pixel(s, std::lround(center(at, kBlock, false) * 2) + 18, 38) >> 24;
        cairo_surface_destroy(s);
        return a;
    };
    CHECK(ink({.focused = false}, Button::close) < ink({.focused = true}, Button::close));
    CHECK(ink({.focused = true, .hovered = Button::close}, Button::close) > ink({.focused = true}, Button::close));
    CHECK(ink({.focused = true, .hovered = Button::close}, Button::minimize) == ink({.focused = true}, Button::minimize));
    CHECK(ink({.focused = true, .hovered = Button::close, .pressed = Button::close}, Button::close) > ink({.focused = true, .hovered = Button::close}, Button::close));
    auto *normal = drawButtons(look, {.focused = true}, 1), *big = drawButtons(look, {.focused = true, .maximized = true}, 1);
    const auto bytes = size_t(cairo_image_surface_get_stride(normal)) * cairo_image_surface_get_height(normal);
    CHECK(std::memcmp(cairo_image_surface_get_data(normal), cairo_image_surface_get_data(big), bytes) != 0);
    cairo_surface_destroy(normal);
    cairo_surface_destroy(big);

    // Titles never get wider than their room, whatever is in them
    for (const char *title : {"kitty", "", "한글 제목이 아주아주아주아주아주아주아주아주 길어요 정말로 길어요", "two\nlines", "\xff\xfe broken"}) {
        auto *s = drawTitle(look, title, true, 200, 1.5);
        CHECK(cairo_image_surface_get_width(s) <= 300 && cairo_image_surface_get_height(s) < kHeight * 1.5);
        cairo_surface_destroy(s);
    }
    std::printf(failed ? "%d failed\n" : "titlebar: all passed\n", failed);
    return failed != 0;
}
