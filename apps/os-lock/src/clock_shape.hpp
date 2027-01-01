// The digits of the lock screen's clock as the pieces that UiUi's glass is made of.
//
// A glass there is the union of rounded bars, turned any way. So each digit is traced once, along the edges of its strokes: a
// straight stroke is one bar with the corners of the digit itself, and a bow is many short ones, each on the tangent. Bars lie on
// a curve far closer than circles would, and it is the direction of the edge that bends the light.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace os_lock {

// In points: a bar around (x, y), `length` long before it is turned by `angle`, clockwise on the screen.
struct ClockPiece {
    double x = 0, y = 0, length = 0, thickness = 0, corner = 0, angle = 0;
    double distance(double px, double py) const; // from its edge, negative inside
    double reachX() const, reachY() const; // of its box, from the middle
    bool operator==(const ClockPiece &) const = default;
};
struct ClockShape {
    double width = 0, height = 0;
    double stroke = 0; // the thickness of its strokes
    std::vector<ClockPiece> pieces;
};
// Spaced by eye, as on a phone: a 1 takes less room than a 0. Only digits and colons. On any thread.
ClockShape clockShape(const std::string &time);

// Solid-mode layout & crisp HiDPI Cairo rasterizer using the same optical spacing and rounded Pretendard SemiBold outlines.
struct ClockSolidLayout {
    struct Glyph {
        char character = 0;
        double x = 0; // offset in points from the left of the layout
    };
    double width = 0, height = 0, stroke = 0;
    std::vector<Glyph> glyphs;
};
ClockSolidLayout clockSolidLayout(std::string_view time);
bool renderClockSolid(const ClockSolidLayout &layout, double scale, std::vector<uint8_t> &bgra, int width, int height, int stride);

// The same pieces in rounds of ones that lie at least `apart` from each other. Whatever overlaps an earlier piece takes the
// renderer a pass of its own, but a whole round goes into one.
std::vector<ClockPiece> inRounds(const std::vector<ClockPiece> &pieces, double apart);

// One digit, sampled `kFine` times a point: 1 is inside. Its pieces fill the same samples. Exposed for tests.
struct ClockMask {
    static constexpr int kFine = 6;
    int width = 0, height = 0;
    std::vector<unsigned char> inside;
};
ClockMask clockMask(char character);

} // namespace os_lock
