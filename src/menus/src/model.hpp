// What the menus show, without views: everything here is a function of the services' state.
#pragma once

#include "UiUiLinux/LinuxSurface.h"
#include "os_services/os_services.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace os_shell::menus {

// ---- Text ----

std::string_view trimmed(std::string_view text);
// One line: runs of whitespace become a space
std::string oneLine(std::string_view text);
std::string firstLetter(std::string_view name);
// "방금 전", "5분 전", "3시간 전", "2일 전"
std::string ago(int64_t thenMs, int64_t nowMs);
int64_t wallClockMs();
std::string agentLabel(std::string_view query);

// ---- Lists ----

struct Entry {
    enum class Kind { App, Task, Calculation, Window, Agent };
    Kind kind = Kind::App;
    std::string id; // app id, task id, window address; the result of a calculation; the agent's prompt
    std::string title, detail;
    std::string icon; // the app whose icon stands for a window
    bool running = false; // a task
    bool operator==(const Entry &) const = default;
};

Entry appEntry(const os_services::DesktopApp &app);
// Up to `limit` apps by score, then the agent. Empty for an empty query.
std::vector<Entry> startMenuResults(std::string_view query, const os_services::DesktopAppsService *apps, size_t limit);
// Two agent tasks at most, running ones first, and recent apps in the remaining places
std::vector<Entry> recentEntries(
    const os_services::DesktopAppsService *apps, const std::vector<os_services::AgentTask> &tasks, size_t limit,
    int64_t nowMs
);
// A calculation, up to 5 windows, up to 8 apps, then the agent. Empty for an empty query.
std::vector<Entry> launcherResults(
    std::string_view query, const std::vector<os_services::HyprWindow> &windows,
    const os_services::DesktopAppsService *apps
);
const char *sectionTitle(Entry::Kind kind);

// ---- Control center ----

struct QuickTile {
    std::string symbol, title, status;
    bool active = false;
    bool enabled = true;
    bool operator==(const QuickTile &) const = default;
};

enum QuickTileIndex { TileWifi, TileBluetooth, TileDnd, TileTheme, TilePower, TileSettings, kQuickTiles };

std::array<QuickTile, kQuickTiles> quickTiles(
    const os_services::NetworkState &network, const os_services::BluetoothState &bluetooth, bool dnd, bool light,
    const os_services::PowerProfileState &profile
);
// The available profile after the active one, or "" when there is nothing to switch to
std::string nextPowerProfile(const os_services::PowerProfileState &profile);
const char *volumeSymbol(double volume, bool muted);
const char *batterySymbol(const os_services::BatteryState &battery);
// "12.4W · 3시간 5분 남음"
std::string batteryDetail(const os_services::BatteryState &battery);

// ---- Toasts ----

inline constexpr double kToastGap = 10;
// From the top. Toasts that do not fit below `limit` get no rectangle.
std::vector<uiui::wayland::Rect> toastRects(const std::vector<double> &heights, double width, double limit);

// ---- Placement ----

// Moves a panel of panels:: to the edge the bar is on. A bar at the top is what panels:: assumes.
// What a surface has to leave free for the bar by itself. A bar that hides reserves nothing, and still comes up
// whenever a popup opens. One that stays has its zone, which already keeps other surfaces away: 0.
int32_t barClearance(const os_services::BarPrefs &prefs);
// Moves a surface that is anchored to the bar's edge out of the bar's way
uiui::wayland::LayerConfig clearOfBar(uiui::wayland::LayerConfig config, const os_services::BarPrefs &prefs);
// A gap away from the bar: at the middle of its edge, or at the end where the clock is
uiui::wayland::LayerConfig besideBar(
    uiui::wayland::LayerConfig config, const os_services::BarPrefs &prefs, bool centered
);

} // namespace os_shell::menus
