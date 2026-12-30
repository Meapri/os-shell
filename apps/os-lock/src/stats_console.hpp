// What --stats answers on stdin, for the end-to-end tests.
#pragma once

#include "lock_screen_controller.hpp"

#include "UiUiLinux/UiUiLinuxHost.h"
#include "UiUiLinux/WaylandApp.h"

#include <string_view>

namespace os_lock {

// "stats", "state" and "controls" of one screen, on stdout. False for anything else.
// The state has the number of dots, which is the length of a password: never offer it with a real one.
bool answerStats(std::string_view command, uiui::wayland::WaylandApp &app, uiui::LinuxHost &host,
                 const LockScreenController &controller);

} // namespace os_lock
