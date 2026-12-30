// Where things live on this desktop. Everything is read from the environment at call time, so tests
// can point a service at a scratch directory.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace os_services {

namespace paths {
std::string home();
std::string runtimeDir(); // $XDG_RUNTIME_DIR
std::string stateDir();   // $XDG_STATE_HOME or ~/.local/state
std::string configDir();  // $XDG_CONFIG_HOME or ~/.config
std::string localBin();   // ~/.local/bin
// $XDG_DATA_HOME, then $XDG_DATA_DIRS, without duplicates
std::vector<std::string> dataDirs();
} // namespace paths

std::string envOr(const char* name, std::string_view fallback);
std::optional<std::string> readFile(const std::string& path);
// Replaces the file in one step, so readers never see half of it. Creates missing directories.
bool writeFileAtomic(const std::string& path, std::string_view content);
bool fileExists(const std::string& path);

std::string_view trim(std::string_view text);
std::vector<std::string> split(std::string_view text, char separator);
std::string toLowerAscii(std::string_view text);

} // namespace os_services
