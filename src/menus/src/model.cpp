#include "model.hpp"

#include "calculator.hpp"
#include "os_services/hangul.hpp"
#include "os_services/json.hpp"
#include "os_shell/bar/bar_model.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <utility>

namespace os_shell::menus {

using namespace os_services;

namespace {
constexpr size_t kLauncherWindows = 5;
constexpr size_t kLauncherApps = 7;
constexpr std::string_view kSpaces = " \t\r\n";

const DesktopApp *appOfWindow(const HyprWindow &window, const DesktopAppsService *apps) {
    return apps ? apps->forWindowClass(window.appClass) : nullptr;
}

// Every word has to be somewhere in the window's title, class or app name; 0 when one is not
int windowScore(const std::vector<TokenMatcher> &tokens, const HyprWindow &window, const DesktopApp *app) {
    const std::u32string texts[] = {
        normalizeForSearch(app ? app->name : ""), normalizeForSearch(window.title), normalizeForSearch(window.appClass)
    };
    int total = 0;
    for (const TokenMatcher &token : tokens) {
        int best = 0;
        for (const auto &text : texts) best = std::max(best, token.quality(text));
        if (best == 0) return 0;
        total += best;
    }
    return total;
}
} // namespace

std::string_view trimmed(std::string_view text) {
    const size_t begin = text.find_first_not_of(kSpaces);
    return begin == text.npos ? std::string_view{} : text.substr(begin, text.find_last_not_of(kSpaces) - begin + 1);
}

std::string oneLine(std::string_view text) {
    std::string out;
    for (const char c : trimmed(text)) {
        const bool space = kSpaces.find(c) != kSpaces.npos;
        if (!space) out += c;
        else if (out.back() != ' ') out += ' ';
    }
    return out;
}

std::string firstLetter(std::string_view name) {
    const auto text = normalizeForSearch(trimmed(name));
    if (text.empty()) return "?";
    const char32_t c = text.front();
    return utf8Encode(std::u32string(1, c >= U'a' && c <= U'z' ? c - 32 : c));
}

int64_t wallClockMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string ago(int64_t thenMs, int64_t nowMs) {
    const int64_t minutes = (nowMs - thenMs) / 60000;
    if (minutes < 1) return "방금 전";
    if (minutes < 60) return std::to_string(minutes) + "분 전";
    if (minutes < 1440) return std::to_string(minutes / 60) + "시간 전";
    return std::to_string(minutes / 1440) + "일 전";
}

std::string agentLabel(std::string_view query) { return "AI에게 물어보기: " + oneLine(query); }

// ---- Lists ----

Entry appEntry(const DesktopApp &app) {
    return {
        .kind = Entry::Kind::App,
        .id = app.id,
        .title = app.name.empty() ? app.id : app.name,
        .detail = oneLine(app.genericName.empty() ? app.comment : app.genericName),
        .icon = app.id,
    };
}

static Entry agentEntry(std::string_view query) {
    return {.kind = Entry::Kind::Agent, .id = std::string(query), .title = agentLabel(query), .detail = {}, .icon = {}};
}

static void appendApps(
    std::vector<Entry> &out, std::string_view query, const DesktopAppsService *apps, size_t limit
) {
    if (!apps) return;
    for (const AppMatch &match : apps->search(query, limit)) out.push_back(appEntry(*match.app));
}

std::vector<Entry> startMenuResults(std::string_view query, const DesktopAppsService *apps, size_t limit) {
    query = trimmed(query);
    std::vector<Entry> out;
    if (query.empty()) return out;
    appendApps(out, query, apps, limit);
    out.push_back(agentEntry(query));
    return out;
}

std::vector<Entry> agentRows(const std::vector<AgentTask> &tasks, int64_t nowMs, size_t limit) {
    constexpr int64_t recent = 60 * 60000;
    std::vector<const AgentTask *> shown;
    for (const AgentTask &task : tasks)
        if (task.running() || (task.finishedAtMs > 0 && nowMs - task.finishedAtMs < recent)) shown.push_back(&task);
    std::ranges::stable_sort(shown, [](const AgentTask *a, const AgentTask *b) {
        if (a->running() != b->running()) return a->running();
        return a->running() ? a->createdAtMs > b->createdAtMs : a->finishedAtMs > b->finishedAtMs;
    });
    if (shown.size() > limit) shown.resize(limit);
    std::vector<Entry> out;
    for (const AgentTask *task : shown) {
        std::string who = task->engine.empty() ? "에이전트" : task->engine;
        if (who[0] >= 'a' && who[0] <= 'z') who[0] = char(who[0] - 32);
        const int64_t minutes = std::max<int64_t>(0, nowMs - task->createdAtMs) / 60000;
        const std::string what = task->running() ? minutes < 1 ? "방금 시작함" : std::to_string(minutes) + "분째 작업 중"
                                 : ago(task->finishedAtMs, nowMs) + (task->status == "done"        ? "에 끝남"
                                                                     : task->status == "cancelled" ? "에 취소됨"
                                                                                                   : "에 오류로 멈춤");
        out.push_back({.kind = Entry::Kind::Task, .id = task->id, .title = oneLine(task->title()), .detail = who + ", " + what,
                       .icon = {}, .running = task->running()});
    }
    return out;
}

static Entry windowEntry(const HyprWindow &window, const DesktopApp *app) {
    const std::string name = app ? app->name : window.appClass;
    return {.kind = Entry::Kind::Window, .id = window.address, .title = window.title.empty() ? name : oneLine(window.title),
            .detail = name, .icon = app ? app->id : ""};
}

std::vector<Entry> launcherResults(
    std::string_view query, const std::vector<HyprWindow> &windows, const DesktopAppsService *apps
) {
    query = trimmed(query);
    std::vector<Entry> out;
    if (query.empty()) {
        std::vector<const HyprWindow *> others; // than the focused one
        for (const HyprWindow &window : windows)
            if (window.focusHistoryId > 0) others.push_back(&window);
        std::ranges::stable_sort(others, {}, &HyprWindow::focusHistoryId);
        for (const HyprWindow *window : others)
            if (out.size() < kLauncherWindows) out.push_back(windowEntry(*window, appOfWindow(*window, apps)));
        return out;
    }
    if (auto result = calculate(query)) {
        out.push_back({.kind = Entry::Kind::Calculation, .id = *result, .title = "= " + *result,
                       .detail = oneLine(query), .icon = {}});
    }
    struct Match {
        const HyprWindow *window;
        const DesktopApp *app;
        int score;
    };
    std::vector<Match> matches;
    const auto tokens = searchTokens(query);
    for (const HyprWindow &window : windows) {
        const DesktopApp *app = appOfWindow(window, apps);
        const int score = tokens.empty() ? 0 : windowScore(tokens, window, app);
        if (score > 0) matches.push_back({&window, app, score});
    }
    std::stable_sort(matches.begin(), matches.end(), [](const Match &a, const Match &b) {
        return a.score != b.score ? a.score > b.score : a.window->focusHistoryId < b.window->focusHistoryId;
    });
    if (matches.size() > kLauncherWindows) matches.erase(matches.begin() + kLauncherWindows, matches.end());
    for (const auto &[window, app, score] : matches) out.push_back(windowEntry(*window, app));
    appendApps(out, query, apps, kLauncherApps);
    out.push_back(agentEntry(query));
    return out;
}

// ---- Start menu ----

namespace {
// Above the first item of a group, and below the last one
double headOf(StartSection section) { return section == StartSection::Task ? kStartSectionTitle : 0; }
double groupHeight(const StartGroup &group) {
    const size_t columns = columnsOf(group.section), rows = (group.count + columns - 1) / columns;
    return headOf(group.section) + double(rows) * (columns > 1 ? kAppTileHeight : kStartRow);
}
} // namespace

uiui::wayland::Rect startItem(const std::vector<StartGroup> &groups, size_t index) {
    double y = 0;
    for (const StartGroup &group : groups) {
        const size_t columns = columnsOf(group.section);
        if (index < group.count) {
            y += headOf(group.section);
            if (columns == 1) return {kStartPad, y + double(index) * kStartRow, kStartWidth - 2 * kStartPad, kStartRow};
            return {kStartPad + double(index % columns) * kAppTile, y + double(index / columns) * kAppTileHeight, kAppTile, kAppTileHeight};
        }
        index -= group.count;
        y += groupHeight(group) + (columns > 1 ? kStartSectionGap : 0);
    }
    return {};
}

double startPageHeight(const std::vector<StartGroup> &groups) {
    double y = 0;
    for (size_t i = 0; i < groups.size(); ++i)
        y += groupHeight(groups[i]) + (columnsOf(groups[i].section) > 1 && i + 1 < groups.size() ? kStartSectionGap : 0);
    return y;
}

double startHeight(const std::vector<StartGroup> &groups, double most) {
    // Never less than four results take
    const double page = std::max(startPageHeight(groups), 4 * kStartRow);
    return std::min(kStartPageTop + page + kStartFoot, most);
}

std::optional<size_t> gridStep(const std::vector<StartGroup> &groups, size_t from, Direction direction) {
    size_t count = 0;
    for (const auto &group : groups) count += group.count;
    if (from >= count) return {};
    if (direction == Direction::Left) return from > 0 ? std::optional(from - 1) : std::nullopt;
    if (direction == Direction::Right) return from + 1 < count ? std::optional(from + 1) : std::nullopt;
    struct Row {
        size_t first, last;
    };
    std::vector<Row> rows;
    size_t at = 0, here = 0;
    for (const auto &group : groups) {
        for (const size_t end = at + group.count; at < end;) {
            const size_t last = std::min(at + columnsOf(group.section), end) - 1;
            if (from >= at && from <= last) here = rows.size();
            rows.push_back({at, last});
            at = last + 1;
        }
    }
    const bool down = direction == Direction::Down;
    if (down ? here + 1 == rows.size() : here == 0) return {};
    const Row &next = rows[down ? here + 1 : here - 1];
    return std::min(next.first + (from - rows[here].first), next.last);
}

// ---- Control center ----

std::array<Connection, kConnections> connections(
    const NetworkState &network, const BluetoothState &bluetooth, bool dnd, size_t notices
) {
    const bool wifi = network.available && network.wifiEnabled, blue = bluetooth.available && bluetooth.powered;
    std::string device = blue ? oneLine(bluetooth.connectedName()) : "";
    const auto connected = std::ranges::count_if(bluetooth.devices, &BluetoothDevice::connected);
    if (!device.empty() && connected > 1) device += " 외 " + std::to_string(connected - 1) + "대";
    else if (!device.empty()) {
        const auto one = std::ranges::find_if(bluetooth.devices, &BluetoothDevice::connected);
        if (one != bluetooth.devices.end() && one->battery >= 0) device += ", " + std::to_string(one->battery) + "%";
    }
    return {{
        {wifi || !network.available ? "wifi" : "wifi.slash", "Wi-Fi",
         !network.available     ? "사용할 수 없음"
         : !wifi                ? "꺼짐"
         : network.ssid.empty() ? "연결 안 됨"
                                : oneLine(network.ssid),
         wifi, network.available},
        {"bluetooth", "블루투스",
         !bluetooth.available ? "사용할 수 없음"
         : !blue              ? "꺼짐"
         : device.empty()     ? "연결 안 됨"
                              : device,
         blue, bluetooth.available},
        {"moon.fill", "방해 금지", std::string(dnd ? "켜짐" : "꺼짐") + (notices ? ", 알림 " + std::to_string(notices) + "개" : ""), dnd, true},
    }};
}

const char *volumeSymbol(double volume, bool muted) {
    return muted || volume <= 0.005 ? "speaker.slash.fill" : "speaker.fill";
}

std::string batteryTime(const BatteryState &battery) {
    if (!battery.available) return "전원 연결됨";
    if (battery.status == BatteryState::Status::Full) return "완충됨";
    if (const auto minutes = battery.minutesLeft()) {
        const int hours = *minutes / 60, rest = *minutes % 60;
        std::string time = hours ? std::to_string(hours) + "시간" : "";
        if (rest || !hours) time += (hours ? " " : "") + std::to_string(rest) + "분";
        return battery.charging() ? "완충까지 " + time : time + " 남음";
    }
    return battery.charging() ? "충전 중" : battery.onAcPower ? "전원 연결됨" : "배터리 사용 중";
}

std::vector<DetailRow> wifiRows(std::vector<WifiNetwork> networks) {
    std::ranges::stable_sort(networks, [](const WifiNetwork &a, const WifiNetwork &b) {
        return a.connected != b.connected ? a.connected : a.signal > b.signal;
    });
    std::vector<DetailRow> rows;
    for (const WifiNetwork &network : networks) {
        // Every access point of a network is listed, and hidden ones have no name to connect to
        if (network.ssid.empty() || std::ranges::find(rows, network.ssid, &DetailRow::id) != rows.end()) continue;
        rows.push_back({.id = network.ssid, .symbol = "wifi", .title = oneLine(network.ssid),
                        .status = network.connected ? "연결됨" : std::to_string(network.signal) + "%",
                        .active = network.connected, .locked = !network.security.empty() && network.security != "--"});
    }
    return rows;
}

std::vector<DetailRow> bluetoothRows(const BluetoothState &bluetooth) {
    std::vector<DetailRow> rows;
    if (!bluetooth.powered) return rows;
    for (const BluetoothDevice &device : bluetooth.devices) {
        const auto kind = [&](std::string_view word) { return device.icon.find(word) != std::string::npos; };
        std::string status = device.connected ? "연결됨" : "";
        if (device.connected && device.battery >= 0) status = "배터리 " + std::to_string(device.battery) + "%";
        rows.push_back({.id = device.address,
                        .symbol = kind("audio") || kind("head") ? "headphones"
                                  : kind("keyboard")            ? "keyboard.fill"
                                  : kind("mouse")               ? "computermouse.fill"
                                  : kind("computer")            ? "laptopcomputer"
                                                                : "bluetooth",
                        .title = oneLine(device.name.empty() ? device.address : device.name), .status = std::move(status),
                        .active = device.connected});
    }
    std::ranges::stable_sort(rows, [](const DetailRow &a, const DetailRow &b) { return a.active > b.active; });
    return rows;
}

std::vector<PowerProfile> powerProfiles(const PowerProfileState &profile) {
    std::vector<PowerProfile> out;
    for (const auto &[id, title] : {std::pair("power-saver", "절전"), std::pair("balanced", "균형"), std::pair("performance", "고성능")})
        if (std::ranges::find(profile.available, id) != profile.available.end()) out.push_back({id, title});
    if (out.size() < 2) out.clear();
    return out;
}

std::vector<DetailRow> audioRows(std::string_view sinksJson, std::string_view defaultSink) {
    std::vector<DetailRow> rows;
    const auto sinks = Json::parse(sinksJson);
    if (!sinks) return rows;
    defaultSink = trimmed(defaultSink);
    for (const Json &sink : sinks->items()) {
        const std::string name = sink["name"].string();
        if (name.empty()) continue;
        const Json &properties = sink["properties"];
        std::string title = properties["node.nick"].string(sink["description"].string(name));
        if (title == "Speaker") title = "스피커";
        else if (title == "Headphones") title = "헤드폰";
        const std::string all = name + properties["device.icon_name"].string() + properties["device.form_factor"].string();
        const auto has = [&](std::string_view word) { return all.find(word) != std::string::npos; };
        rows.push_back({.id = name,
                        .symbol = has("hdmi") || has("HDMI") || has("display") ? "display"
                                  : has("bluez") || has("head")                ? "headphones"
                                                                               : "speaker.wave.2.fill",
                        .title = oneLine(title), .status = name == defaultSink ? "사용 중" : "", .active = name == defaultSink});
    }
    return rows;
}

ControlLayout controlLayout(const ControlParts &parts) {
    ControlLayout at{};
    double y = kControlPad;
    const auto next = [&y](double &line, bool shown, double step) {
        line = y;
        if (shown) y += step;
    };
    next(at.header, true, 48);
    next(at.charge, parts.battery, 24);
    next(at.wifi, true, 52);
    next(at.bluetooth, true, 52);
    next(at.quiet, parts.notices, 52);
    y += 10;
    next(at.brightness, parts.brightness, 44);
    next(at.volume, parts.volume, 44);
    const bool levels = parts.brightness || parts.volume;
    y += levels ? 12 : 0;
    double end = y - (levels ? 24 : 10);
    next(at.profiles, parts.profiles, 58);
    if (parts.profiles) end = at.profiles + 34;
    next(at.media, parts.media, 62);
    at.position = y;
    if (parts.media) end = y + 8;
    at.height = end + kControlPad;
    return at;
}

// ---- Placement ----

int32_t barClearance(const BarPrefs &prefs) {
    return prefs.autoHide ? bar::barDepth(prefs.edge == "left" || prefs.edge == "right") : 0;
}

uiui::wayland::LayerConfig clearOfBar(uiui::wayland::LayerConfig config, const BarPrefs &prefs) {
    using namespace uiui::wayland;
    const auto [anchor, margin] = prefs.edge == "top"     ? std::pair(AnchorTop, &config.margins.top)
                                  : prefs.edge == "left"  ? std::pair(AnchorLeft, &config.margins.left)
                                  : prefs.edge == "right" ? std::pair(AnchorRight, &config.margins.right)
                                                        : std::pair(AnchorBottom, &config.margins.bottom);
    if (config.anchors & anchor) *margin += barClearance(prefs);
    return config;
}

uiui::wayland::LayerConfig besideBar(uiui::wayland::LayerConfig config, const BarPrefs &prefs, BarEnd end) {
    using namespace uiui::wayland;
    constexpr int32_t gap = 8;
    const bool side = prefs.edge == "left" || prefs.edge == "right", start = end == BarEnd::Start;
    config.margins = {};
    if (side) {
        config.anchors = (prefs.edge == "left" ? AnchorLeft : AnchorRight) | (start ? AnchorTop : AnchorBottom);
        (prefs.edge == "left" ? config.margins.left : config.margins.right) = gap;
        (start ? config.margins.top : config.margins.bottom) = gap;
    } else {
        config.anchors = (prefs.edge == "top" ? AnchorTop : AnchorBottom) | (start ? AnchorLeft : AnchorRight);
        (prefs.edge == "top" ? config.margins.top : config.margins.bottom) = gap;
        (start ? config.margins.left : config.margins.right) = gap;
    }
    return clearOfBar(std::move(config), prefs);
}

} // namespace os_shell::menus
