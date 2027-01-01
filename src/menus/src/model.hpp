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
    std::string icon; // the app whose icon stands for a window
    bool running = false; // a task
    bool operator==(const Entry &) const = default;
};

Entry appEntry(const os_services::DesktopApp &app);
// Up to `limit` apps by score, then the agent. Empty for an empty query.
std::vector<Entry> startMenuResults(std::string_view query, const os_services::DesktopAppsService *apps, size_t limit);
// What the agent is at, the newest first, and then what it finished within the last hour. `running` tells them apart.
std::vector<Entry> agentRows(const std::vector<os_services::AgentTask> &tasks, int64_t nowMs, size_t limit = 2);
// A calculation, up to 5 windows, up to 7 apps, then the agent. For an empty query the open windows, the one used
// before this one first: Return goes back to it.
std::vector<Entry> launcherResults(
    std::string_view query, const std::vector<os_services::HyprWindow> &windows,
    const os_services::DesktopAppsService *apps
);

// ---- Start menu ----

// One sheet, 528 wide: a heading with one button, a page of apps and of what the agent does, and at the foot, right
// above the bar the pointer came from, the field and three round buttons.
inline constexpr size_t kStartColumns = 6, kStartResults = 5;
inline constexpr double kStartWidth = 528, kStartPad = 24, kStartHeight = 412;
inline constexpr double kStartPageTop = 60;              // where the first line of apps begins
inline constexpr double kStartField = 34;                // and the buttons beside it
inline constexpr double kStartFoot = kStartPad + kStartField + 20; // what the page leaves free below it
inline constexpr double kAppTile = (kStartWidth - 2 * kStartPad) / double(kStartColumns), kAppTileHeight = 80;
inline constexpr double kStartRow = 40, kStartSectionTitle = 22, kStartSectionGap = 12;

// From the left end of a screen this wide to the sheet: 198 on 1280, and never nearer than 8
constexpr int32_t startLeft(int32_t screen) { return screen / 2 - 442 > 8 ? screen / 2 - 442 : 8; }

enum class StartSection { Pinned, All, Task, Found, Agent };
constexpr size_t columnsOf(StartSection section) {
    return section == StartSection::Pinned || section == StartSection::All ? kStartColumns : 1;
}
struct StartGroup {
    StartSection section;
    size_t count;
    bool operator==(const StartGroup &) const = default;
};
// Where the item is on the page, across all groups; an empty one when there is none
uiui::wayland::Rect startItem(const std::vector<StartGroup> &groups, size_t index);
// Of everything on the page
double startPageHeight(const std::vector<StartGroup> &groups);
// The sheet around the pins and the agent's work: as tall as they are, and no taller than `most`
double startHeight(const std::vector<StartGroup> &groups, double most);

enum class Direction { Up, Down, Left, Right };
// Each group starts a new row: left and right in reading order, up and down in the column
std::optional<size_t> gridStep(const std::vector<StartGroup> &groups, size_t from, Direction direction);

// ---- Control center ----

// Something with a switch and a page of its own
struct Connection {
    std::string symbol, title, status;
    bool on = false;
    bool available = true;
    bool operator==(const Connection &) const = default;
};
enum ConnectionIndex { Wifi, Bluetooth, Quiet, kConnections };

// "우리집 5G"; "버즈3 프로, 82%"; "꺼짐, 알림 3개"
std::array<Connection, kConnections> connections(
    const os_services::NetworkState &network, const os_services::BluetoothState &bluetooth, bool dnd, size_t notices
);
const char *volumeSymbol(double volume, bool muted);
// "5시간 12분 남음", "완충까지 40분"
std::string batteryTime(const os_services::BatteryState &battery);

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

// One sheet, 312 wide. What the machine has nothing to say on gives its room back.
inline constexpr double kControlWidth = 312, kControlPad = 14;
struct ControlParts {
    bool battery = true, notices = true, brightness = true, volume = true, profiles = true, media = true;
};
// Where each line begins; one that is not there is where it would be
struct ControlLayout {
    double header, charge, wifi, bluetooth, quiet, brightness, volume, profiles, media, position, height;
};
ControlLayout controlLayout(const ControlParts &parts);

// ---- Placement ----

// What a surface has to leave free for the bar by itself. A bar that hides reserves nothing, and still comes up
// whenever a popup opens. One that stays has its zone, which already keeps other surfaces away: 0.
int32_t barClearance(const os_services::BarPrefs &prefs);
// Moves a surface that is anchored to the bar's edge out of the bar's way
uiui::wayland::LayerConfig clearOfBar(uiui::wayland::LayerConfig config, const os_services::BarPrefs &prefs);
// 8 from the bar and 8 from the end of the screen: at the bar's start (left, or up), or at its end where the clock is
enum class BarEnd { Start, End };
uiui::wayland::LayerConfig besideBar(uiui::wayland::LayerConfig config, const os_services::BarPrefs &prefs, BarEnd end);

} // namespace os_shell::menus
