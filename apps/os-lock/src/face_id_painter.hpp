// Draws the Lumen ID glyph: four brackets around a face, which close into a ring, tumble once like a gyroscope, and
// open at one corner to let a checkmark out. It is ink on the wallpaper, with nothing behind or around it.
//
// All of it is a function of one FaceIdPose, so any state can turn into any other one midway.
#pragma once

#include "UiUi/Images/Image.h"

#include <memory>

namespace os_lock {

struct FaceIdPose {
    // Half its extent in points, without the line's own half
    double glyph = 17, ink = 1;
    // Brackets: 1 is their natural size
    double brackets = 1;
    // 0: four brackets, 1: one closed circle. Then how far that has opened again.
    double closed = 0, opened = 0;
    // The face between them, 0 is gone, and how much it frowns
    double face = 1, frown = 0;
    // 0..pi, how far the rings have tumbled around the closed circle. Flat at both ends.
    double tumble = 0;
    // 0..1: the brackets have found a face, all of it is verified, and how much of the checkmark is drawn
    double locked = 0, green = 0, check = 0;
    // 0..1: nobody is looked for any more
    double resting = 0;

    bool operator==(const FaceIdPose &) const = default;
};

// The picture is a square around the center of the glyph, with room for a ring that tumbles.
inline constexpr double kFaceIdCanvas = 60;

std::shared_ptr<const uiui::Image> faceIdImage(const FaceIdPose &pose, double scale, bool light);

} // namespace os_lock
