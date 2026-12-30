#include "model.hpp"

#include "calculator.hpp"
#include "os_services/hangul.hpp"
#include "os_services/json.hpp"
#include "os_shell/bar/bar_model.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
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

std::optional<Entry> runningTask(const std::vector<AgentTask> &tasks) {
    const AgentTask *newest = nullptr;
    size_t count = 0;
    for (const AgentTask &task : tasks) {
        if (!task.running()) continue;
        ++count;
        if (!newest || task.createdAtMs > newest->createdAtMs) newest = &task;
    }
    if (!newest) return {};
    return Entry{.kind = Entry::Kind::Task, .id = newest->id, .title = oneLine(newest->title()),
                 .detail = count > 1                       ? "외 " + std::to_string(count - 1) + "개 진행 중"
                           : !newest->currentTool.empty() ? oneLine(newest->currentTool)
                                                          : "진행 중",
                 .icon = "progress.indicator"};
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

double startResultsHeight(size_t apps) {
    constexpr double row = 44;
    // The field, the apps, a divider gap, the AI row, and the action bar
    if (apps == 0) return kStartField + 8 + row + 10;
    return kStartField + 8 + double(apps) * row + kGroupGap + row + 8 + kStartFoot;
}

std::optional<size_t> gridStep(const std::vector<size_t> &sections, size_t columns, size_t from, Direction direction) {
    size_t count = 0;
    for (const size_t section : sections) count += section;
    if (from >= count) return {};
    if (direction == Direction::Left) return from > 0 ? std::optional(from - 1) : std::nullopt;
    if (direction == Direction::Right) return from + 1 < count ? std::optional(from + 1) : std::nullopt;
    struct Row {
        size_t first, last;
    };
    std::vector<Row> rows;
    size_t at = 0, here = 0;
    for (const size_t section : sections) {
        for (const size_t end = at + section; at < end;) {
            const size_t last = std::min(at + columns, end) - 1;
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
    const NetworkState &network, const BluetoothState &bluetooth, bool dnd, const std::vector<Notification> &history
) {
    const std::string device = bluetooth.connectedName(), count = std::to_string(history.size()) + "개";
    std::string news = "새 알림 없음";
    if (dnd) news = history.empty() ? "방해 금지" : "방해 금지 · " + count;
    else if (!history.empty()) {
        news = history.front().appName.empty() ? "알림" : oneLine(history.front().appName);
        if (history.size() > 1) news += " 외 " + std::to_string(history.size() - 1) + "개";
    }
    return {{
        {network.wifiEnabled ? "wifi" : "wifi.slash", "Wi-Fi",
         !network.available     ? "사용할 수 없음"
         : !network.wifiEnabled ? "꺼짐"
         : network.ssid.empty() ? "연결 안 됨"
                                : network.ssid,
         network.wifiEnabled, network.available},
        {"bluetooth", "블루투스",
         !bluetooth.available ? "사용할 수 없음"
         : !bluetooth.powered ? "꺼짐"
         : device.empty()     ? "연결 안 됨"
                              : device,
         bluetooth.powered, bluetooth.available},
        {dnd ? "bell.slash" : "bell", "알림", news, !dnd, true},
    }};
}

const char *volumeSymbol(double volume, bool muted) {
    if (muted || volume <= 0.005) return "speaker.slash.fill";
    return volume < 0.34 ? "speaker.wave.1.fill" : volume < 0.67 ? "speaker.wave.2.fill" : "speaker.wave.3.fill";
}

const char *batterySymbol(const BatteryState &battery) {
    if (!battery.available || battery.charging()) return "battery.100.bolt";
    return battery.percent > 87   ? "battery.100"
           : battery.percent > 62 ? "battery.75"
           : battery.percent > 37 ? "battery.50"
           : battery.percent > 10 ? "battery.25"
                                  : "battery.0";
}

std::string batteryDetail(const BatteryState &battery) {
    using Status = BatteryState::Status;
    std::string out;
    const auto append = [&out](const std::string &part) { out += (out.empty() ? "" : " · ") + part; };
    if (battery.watts && *battery.watts >= 0.05) {
        char watts[24];
        std::snprintf(watts, sizeof watts, "%.1fW", *battery.watts);
        append(watts);
    }
    if (battery.status == Status::Full) {
        append("완충됨");
    } else if (const auto minutes = battery.minutesLeft()) {
        const int hours = *minutes / 60, rest = *minutes % 60;
        std::string time = hours ? std::to_string(hours) + "시간" : "";
        if (rest || !hours) time += (hours ? " " : "") + std::to_string(rest) + "분";
        append(battery.charging() ? "완충까지 " + time : time);
    } else if (battery.charging()) {
        append("충전 중");
    } else if (battery.onAcPower) {
        append("전원 연결됨");
    }
    return out;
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

double FaderScale::position(double value) const { return start + std::clamp(value, 0.0, 1.0) * length; }

double FaderScale::valueAt(double x) const { return length > 0 ? std::clamp((x - start) / length, 0.0, 1.0) : 0; }

ControlRows controlRows(bool media) {
    ControlRows at{};
    double y = 8;
    at.header = y;
    y += kControlHeader + 8;
    at.bentoRow1 = y;
    y += kBentoHeight + 8;
    at.bentoRow2 = y;
    y += kBentoHeight + 8;
    at.brightness = y;
    y += kFaderRow + 8;
    at.volume = y;
    y += kFaderRow + 8;
    at.media = y;
    if (media) y += kMediaRow + 8;
    at.inbox = y;
    y += kInboxPill + 8;
    at.height = y;
    return at;
}

double pageHeight(size_t rows, double row) {
    constexpr double end = 10, room = kControlHeight - kPageHeader;
    const double most = (std::floor(room / row - 0.5) + 0.5) * row;
    return kPageHeader + std::min(double(std::max<size_t>(rows, 1)) * row + end, most);
}

// ---- Toasts ----

std::vector<uiui::wayland::Rect> toastRects(const std::vector<double> &heights, double width) {
    std::vector<uiui::wayland::Rect> out;
    double y = 0;
    for (const double height : heights) {
        out.push_back({0, y, width, height});
        y += height + kCardGap;
    }
    return out;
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

uiui::wayland::LayerConfig besideBar(
    uiui::wayland::LayerConfig config, const BarPrefs &prefs, bool centered
) {
    using namespace uiui::wayland;
    constexpr int32_t gap = 8;
    // In line with the end of the bar
    const int32_t end = centered ? 0 : bar::kEndMargin;
    if (prefs.edge == "top") {
        config.anchors = centered ? AnchorTop : AnchorTop | AnchorRight;
        config.margins = {.top = gap, .right = end, .bottom = 0, .left = 0};
    } else if (prefs.edge == "left") {
        config.anchors = centered ? AnchorLeft : AnchorBottom | AnchorLeft;
        config.margins = {.top = 0, .right = 0, .bottom = end, .left = gap};
    } else if (prefs.edge == "right") {
        config.anchors = centered ? AnchorRight : AnchorBottom | AnchorRight;
        config.margins = {.top = 0, .right = gap, .bottom = end, .left = 0};
    } else {
        config.anchors = centered ? AnchorBottom : AnchorBottom | AnchorRight;
        config.margins = {.top = 0, .right = end, .bottom = gap, .left = 0};
    }
    return clearOfBar(std::move(config), prefs);
}

} // namespace os_shell::menus
