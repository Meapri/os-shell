// Pictures drawn to the pixel, in the size they are shown in. The renderer samples an image between four of its pixels
// and no more, which leaves steps in a drawing that is shown much smaller than it is.
#pragma once

#include "Scene/ImageContent.h"

#include <cstdint>
#include <span>

namespace os_shell::core {

// The middle of the picture, as much as fills width x height, as premultiplied BGRA8 rows of `stride` bytes. Every pixel
// takes in all of the picture that lies below it. False, and nothing is drawn, without a picture or room for it.
bool renderCover(const ipr::ImageSource &picture, std::span<uint8_t> bgra, int width, int height, int stride);

} // namespace os_shell::core
