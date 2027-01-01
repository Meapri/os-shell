#include "../titlebar.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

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
    // Every point of the bar belongs to one button or to none, at any fraction of a pixel, and both sides mirror each other
    for (double width = 0.5; width < 400; width += 7.25) {
        const double y = 19;
        int seen = 0;
        auto last = Button::none;
        for (double x = 0.1; x < width; x += 1.0 / 3) { // never on a border, which is rounded
            const auto left = buttonAt(x, y, width, true);
            CHECK(left == buttonAt(width - x, y, width, false));
            CHECK(left == Button::none || fits(left, width));
            if (left != last) seen += left != Button::none, last = left;
        }
        CHECK(seen == fits(Button::close, width) + fits(Button::maximize, width) + fits(Button::minimize, width));
    }
    CHECK(buttonAt(776 - 18.5, 37.99, 800, false) == Button::close && buttonAt(776 - 18.51, 37.99, 800, false) == Button::maximize);
    CHECK(buttonAt(800, 19, 800, false) == Button::none && buttonAt(799.99, 0, 800, false) == Button::close && buttonAt(-0.01, 19, 800, true) == Button::none);
    // A narrow bar loses minimize first and close last, and what is not there can't be pressed
    CHECK(fits(Button::minimize, kBlock) && !fits(Button::none, 800));
    CHECK(!fits(Button::minimize, 100) && fits(Button::maximize, 100) && !fits(Button::maximize, 60) && fits(Button::close, 60) && !fits(Button::close, 30));
    for (const bool left : {false, true}) {
        CHECK(buttonAt(center(Button::minimize, 100, left), 19, 100, left) == Button::none && buttonAt(center(Button::close, 100, left), 19, 100, left) == Button::close);
        for (double x = 0; x < 30; ++x) CHECK(buttonAt(x, 19, 30, left) == Button::none);
    }

    // Only the release of a press that was taken is ours
    Taken taken;
    CHECK(!taken.forget(272)); // pressed in the app
    taken.take(272);
    CHECK(!taken.forget(273) && taken.forget(272) && !taken.forget(272));
    taken.take(272), taken.take(272), taken.take(273); // the first release got lost
    CHECK(taken.forget(272) && !taken.forget(272) && taken.forget(273) && taken.held.empty());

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
    // A narrow picture is as wide as its bar and has only whole buttons
    for (const double width : {0.0, 1.0, 20.0, 36.0, 60.0, 100.0, 121.9, 122.0, 800.0})
        for (const double scale : {1.0, 1.25, 1.5, 2.0})
            for (const bool left : {false, true}) {
                look.left = left;
                auto *s = drawButtons(look, {.focused = true}, scale, width);
                const double block = std::clamp(width, 1.0, kBlock);
                CHECK(cairo_surface_status(s) == CAIRO_STATUS_SUCCESS && cairo_image_surface_get_width(s) == std::lround(block * scale));
                int runs = 0;
                bool on = false;
                for (int x = 0; x < cairo_image_surface_get_width(s); ++x) {
                    const bool now = pixel(s, x, std::lround(19 * scale)) >> 24;
                    runs += now && !on, on = now;
                }
                CHECK(runs == fits(Button::close, width) + fits(Button::maximize, width) + fits(Button::minimize, width));
                cairo_surface_destroy(s);
            }
    look.left = false;
    // The glyphs can be told from their ground in both themes, with and without focus (3:1, WCAG 1.4.11)
    for (const auto &[background, foreground] : {std::pair{"#fafafa", "#09090b"}, std::pair{"#09090b", "#fafafa"}})
        for (const bool focused : {false, true}) {
            const double dim = focused ? 1 : 0.5, back = parseColor(background)->r, front = parseColor(foreground)->r;
            const auto light = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
            const double ground = back + (front - back) * 0.10 * dim, ink = ground + (front - ground) * dim;
            CHECK((std::max(light(ground), light(ink)) + 0.05) / (std::min(light(ground), light(ink)) + 0.05) >= 3);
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
    // A huge one takes no longer than a long one, and is not cut through a character
    std::string huge;
    while (huge.size() < 1 << 20) huge += "가a";
    const auto start = std::chrono::steady_clock::now();
    auto *s = drawTitle(look, huge, true, 900, 1.5);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(100) && cairo_image_surface_get_width(s) <= 1350);
    cairo_surface_destroy(s);
    std::printf(failed ? "%d failed\n" : "titlebar: all passed\n", failed);
    return failed != 0;
}
