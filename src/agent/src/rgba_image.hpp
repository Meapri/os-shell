// The live frames of ScreencopyService as images UiUi can show.
#pragma once

#include "UiUi/Images/Image.h"
#include "os_services/service.hpp"

#include <memory>

namespace os_shell::agent {

// One pixel of the picture is one pixel on a display of this scale. nullptr for an empty or broken picture.
std::shared_ptr<const uiui::Image> imageFromRgba(const os_services::ImagePtr &picture, double scale = 1);

} // namespace os_shell::agent
