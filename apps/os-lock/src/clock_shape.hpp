// The digits of the lock screen's clock as the pieces that UiUi's glass is made of.
//
// A glass there is the union of circles and rounded bars. Any outline is one, too: of the largest circles that fit into it, along
// the middle of its strokes. So the digits are traced once, and then they are glass like every other one, bent and lit at their
// own edges.
#pragma once

#include <string>
#include <vector>

namespace os_lock {

// In points. A circle, or a bar with round ends.
struct ClockPiece {
    double x = 0, y = 0, width = 0, height = 0;
    double radius() const { return (width < height ? width : height) / 2; }
    bool operator==(const ClockPiece &) const = default;
};
struct ClockShape {
    double width = 0, height = 0;
    double stroke = 0; // the thickest place
    std::vector<ClockPiece> pieces;
};
// Every digit takes the same width, so the time does not shift as it passes. Only digits and colons. On any thread.
ClockShape clockShape(const std::string &time);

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
