// What the menus show, without views: everything here is a function of the services' state.
#pragma once

#include "UiUiLinux/LinuxSurface.h"
#include "os_services/os_services.hpp"

#include <array>
#include <cstdint>
#include <optional>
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
    std::string icon; // the app whose icon stands for a window; a task's symbol
    bool running = false; // a task
    bool operator==(const Entry &) const = default;
};

Entry appEntry(const os_services::DesktopApp &app);
// Up to `limit` apps by score, then the agent. Empty for an empty query.
std::vector<Entry> startMenuResults(std::string_view query, const os_services::DesktopAppsService *apps, size_t limit);
// The agent's work that is going on, the newest first in the title. Nothing when there is none.
std::optional<Entry> runningTask(const std::vector<os_services::AgentTask> &tasks);
// A calculation, up to 5 windows, up to 7 apps, then the agent. For an empty query the open windows, the one used
// before this one first: Return goes back to it.
std::vector<Entry> launcherResults(
    std::string_view query, const std::vector<os_services::HyprWindow> &windows,
    const os_services::DesktopAppsService *apps
);
// ---- Start menu ----

// One generous glass sheet: floating pill search bar + quick actions, 6-column pinned apps, and all apps below.
inline constexpr size_t kStartColumns = 6, kStartResults = 6;
inline constexpr double kStartPad = 10, kStartGap = 8;
inline constexpr double kAppTile = 98, kAppTileHeight = 94;
inline constexpr double kStartWidth = 2 * kStartPad + kStartColumns * kAppTile + (kStartColumns - 1) * kStartGap; // 648
inline constexpr double kStartField = 64, kStartFoot = 48, kStartCard = 452, kStartHeight = kStartCard + kStartFoot;
// As tall as what was found, which never scrolls
double startResultsHeight(size_t apps);

enum class Direction { Up, Down, Left, Right };
// Through sections of a grid, each of which starts a new row: left and right in reading order, up and down in the column
std::optional<size_t> gridStep(const std::vector<size_t> &sections, size_t columns, size_t from, Direction direction);

// ---- Control center ----

// Something with a switch and a page of its own
struct Connection {
    std::string symbol, title, status;
    bool on = false;
    bool available = true;
    bool operator==(const Connection &) const = default;
};
enum ConnectionIndex { Wifi, Bluetooth, Inbox, kConnections };

std::array<Connection, kConnections> connections(
    const os_services::NetworkState &network, const os_services::BluetoothState &bluetooth, bool dnd,
    const std::vector<os_services::Notification> &history
);
const char *volumeSymbol(double volume, bool muted);
const char *batterySymbol(const os_services::BatteryState &battery);
// "12.4W · 3시간 5분"
std::string batteryDetail(const os_services::BatteryState &battery);

struct DetailRow {
    std::string id; // SSID, address or sink
    std::string symbol, title, status;
    bool active = false;
    bool locked = false;
    bool operator==(const DetailRow &) const = default;
};

// One row per network, the connected one first, then by signal
std::vector<DetailRow> wifiRows(std::vector<os_services::WifiNetwork> networks);
std::vector<DetailRow> bluetoothRows(const os_services::BluetoothState &bluetooth);
struct PowerProfile {
    std::string id, title;
    bool operator==(const PowerProfile &) const = default;
};
// What the machine has of the three, from slow to fast. Nothing when there is nothing to choose.
std::vector<PowerProfile> powerProfiles(const os_services::PowerProfileState &profile);
// From `pactl -f json list sinks` and `pactl get-default-sink`
std::vector<DetailRow> audioRows(std::string_view sinksJson, std::string_view defaultSink);

// Where the values from 0 to 1 are along a fader
struct FaderScale {
    double start, length;
    double position(double value) const;
    double valueAt(double x) const;
};

// One unified Bento glass sheet: header strip, 2x2 tactile Bento tiles, lush pill sliders, collapsible Now Playing
// well, and a calm Notifications summary pill. Sub-pages transition smoothly in-place inside the exact same sheet.
struct ControlRows {
    double header;
    double bentoRow1, bentoRow2;
    double brightness, volume;
    double media;
    double inbox;
    double height;
};
inline constexpr double kControlWidth = 372, kControlHeight = 468;
inline constexpr double kControlHeader = 36, kBentoHeight = 64, kFaderRow = 40, kMediaRow = 68, kInboxPill = 48;
inline constexpr double kGroupGap = 16;
inline constexpr double kPageHeader = 52; // 10 + 32 + 10
inline constexpr double kDetailRow = 44, kInboxRow = 60;
ControlRows controlRows(bool media);
// As tall as its rows. Half of one says that there are more.
double pageHeight(size_t rows, double row);

// ---- Toasts ----

inline constexpr double kCardGap = 8;

// One below the other, from the top
std::vector<uiui::wayland::Rect> toastRects(const std::vector<double> &heights, double width);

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
