// Draws the Lumen ID glyph, and nothing around it: four brackets around a face that can look around in depth, close
// into a ring, tumble like a gyroscope and settle as a checkmark.
//
// All of it is a function of one FaceIdPose, so any state can turn into any other one midway.
#pragma once

#include "UiUi/Images/Image.h"

#include <memory>

namespace os_lock {

struct FaceIdPose {
    // Half its extent in points, and how opaque its ink is
    double glyph = 18.5, ink = 1;
    // Brackets: 1 is their natural size
    double brackets = 1;
    // 0: four brackets, 1: one closed circle
    double closed = 0;
    // The face between them: 0 is gone. Radians to the right and down, and 0..1 for the rest.
    double face = 1, yaw = 0, pitch = 0, blink = 0, frown = 0;
    // 0..pi, how far the rings have tumbled around the closed circle. Flat at both ends.
    double tumble = 0;
    // 0..1: the ink is emerald, and how much of the checkmark is drawn
    double green = 0, check = 0;
    bool operator==(const FaceIdPose &) const = default;
};

// The picture is a square around the middle of the glyph, with room for all it does
inline constexpr double kFaceIdCanvas = 64;

// White, and emerald once it is `green`: the same on a light wallpaper, which has a shadow over it
std::shared_ptr<const uiui::Image> faceIdImage(const FaceIdPose &pose, double scale);

} // namespace os_lock
