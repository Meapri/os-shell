// The side of the window buttons in other programs: GTK's gtk-decoration-layout, and the key of the GNOME
// desktop with the same words, which GTK, Qt's decoration and the settings portal follow while they run.
#pragma once

#include <string>
#include <string_view>

// "left" or "right", as in BarPrefs: ":minimize,maximize,close" on the right, closing first on the left
std::string buttonLayout(std::string_view corner);

// The settings.ini with only that line replaced, or added to [Settings] where it is missing
std::string withButtonLayout(std::string_view source, std::string_view layout);

// Both versions of GTK. A symlink stays one. False when a file could not be written.
bool writeButtonLayout(const std::string &configDir, std::string_view layout);
