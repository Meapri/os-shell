// Preferences shared with the Quickshell shell (bar) and new ones of the native shell.
#pragma once

#include "os_services/json.hpp"

#include <string>
#include <string_view>

namespace os_services {

// ~/.local/state/quickshell-bar-prefs.json, plus the bare edge word in quickshell-bar-edge that
// Hyprland's drag zones (hmp.lua) read
struct BarPrefs {
    std::string edge = "bottom"; // "bottom", "top", "left" or "right"
    bool autoHide = true;
    std::string windowControlsCorner = "right"; // "right" (Windows) or "left" (macOS)

    bool operator==(const BarPrefs&) const = default;
    static bool validEdge(std::string_view edge);
    static bool validCorner(std::string_view corner);
    // Anything missing or invalid keeps its default
    static BarPrefs load(const std::string& stateDir);
    // Keeps keys it does not know
    bool save(const std::string& stateDir) const;
};

// ~/.local/state/os-shell-prefs.json: a free-form object for the native shell and os-settings
class ShellPrefs {
public:
    explicit ShellPrefs(std::string path) : path_(std::move(path)) {}

    // Returns true when something changed. A broken file is left alone and changes nothing.
    bool load();
    const Json& get(std::string_view key) const { return values_[key]; }
    const Json& all() const { return values_; }
    // Merges with what is on disk, so two programs can write different keys. False on a write error.
    bool set(std::string_view key, Json value);

private:
    std::string path_;
    Json values_ = Json::object();
};

} // namespace os_services
