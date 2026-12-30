#include "model.hpp"

#include "calculator.hpp"
#include "os_services/hangul.hpp"
#include "os_shell/bar/bar_model.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>

namespace os_shell::menus {

using namespace os_services;

namespace {
constexpr size_t kLauncherWindows = 5;
constexpr size_t kLauncherApps = 8;
constexpr size_t kRecentTasks = 2;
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

std::string agentLabel(std::string_view query) { return "에이전트에게 물어보기: " + oneLine(query); }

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

std::vector<Entry> recentEntries(
    const DesktopAppsService *apps, const std::vector<AgentTask> &tasks, size_t limit, int64_t nowMs
) {
    std::vector<const AgentTask *> chosen;
    for (const AgentTask &task : tasks) chosen.push_back(&task);
    std::stable_sort(chosen.begin(), chosen.end(), [](const AgentTask *a, const AgentTask *b) {
        return a->running() != b->running() ? a->running() : a->createdAtMs > b->createdAtMs;
    });
    if (const size_t most = std::min(kRecentTasks, limit); chosen.size() > most) chosen.erase(chosen.begin() + long(most), chosen.end());
    std::vector<Entry> out;
    for (const AgentTask *task : chosen) {
        const char *status = task->running()              ? "실행 중"
                             : task->status == "done"      ? "완료"
                             : task->status == "cancelled" ? "취소됨"
                                                           : "실패";
        std::string detail = task->running() && !task->currentTool.empty() ? oneLine(task->currentTool)
                             : task->running()                             ? status
                                               : status + (" · " + ago(task->createdAtMs, nowMs));
        out.push_back({.kind = Entry::Kind::Task, .id = task->id, .title = oneLine(task->title()),
                       .detail = std::move(detail), .icon = {}, .running = task->running()});
    }
    if (apps && out.size() < limit) {
        for (const DesktopApp *app : apps->recent(limit - out.size())) {
            Entry entry = appEntry(*app);
            const auto record = apps->history().find(app->id);
            if (record != apps->history().end()) entry.detail = ago(record->second.lastMs, nowMs);
            out.push_back(std::move(entry));
        }
    }
    return out;
}

std::vector<Entry> launcherResults(
    std::string_view query, const std::vector<HyprWindow> &windows, const DesktopAppsService *apps
) {
    query = trimmed(query);
    std::vector<Entry> out;
    if (query.empty()) return out;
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
    for (const auto &[window, app, score] : matches) {
        const std::string name = app ? app->name : window->appClass;
        out.push_back({.kind = Entry::Kind::Window, .id = window->address,
                       .title = window->title.empty() ? name : oneLine(window->title), .detail = name,
                       .icon = app ? app->id : ""});
    }
    appendApps(out, query, apps, kLauncherApps);
    out.push_back(agentEntry(query));
    return out;
}

const char *sectionTitle(Entry::Kind kind) {
    switch (kind) {
        case Entry::Kind::App: return "앱";
        case Entry::Kind::Task: return "에이전트 작업";
        case Entry::Kind::Calculation: return "계산";
        case Entry::Kind::Window: return "열린 창";
        case Entry::Kind::Agent: return "에이전트";
    }
    return "";
}

// ---- Control center ----

std::array<QuickTile, kQuickTiles> quickTiles(
    const NetworkState &network, const BluetoothState &bluetooth, bool dnd, bool light, const PowerProfileState &profile
) {
    const std::string connected = bluetooth.connectedName();
    const bool saver = profile.active == "power-saver", fast = profile.active == "performance";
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
         : connected.empty()  ? "켜짐"
                              : connected,
         bluetooth.powered, bluetooth.available},
        {dnd ? "bell.slash.fill" : "bell.fill", "방해 금지", dnd ? "켜짐" : "꺼짐", dnd, true},
        {light ? "sun.max.fill" : "moon.fill", "테마", light ? "라이트" : "다크", !light, true},
        {saver ? "leaf.fill" : "bolt.fill", "전원 프로필",
         saver                           ? "절전"
         : fast                          ? "고성능"
         : profile.active == "balanced"  ? "균형"
         : profile.active.empty()        ? "사용할 수 없음"
                                         : profile.active,
         saver || fast, !nextPowerProfile(profile).empty()},
        {"gearshape.fill", "설정", "모두 보기", false, true},
    }};
}

std::string nextPowerProfile(const PowerProfileState &profile) {
    static constexpr std::array<const char *, 3> order{"power-saver", "balanced", "performance"};
    const auto active = std::find(order.begin(), order.end(), profile.active);
    const size_t start = active == order.end() ? 0 : size_t(active - order.begin());
    for (size_t step = 1; step <= order.size(); ++step) {
        const std::string next = order[(start + step) % order.size()];
        if (next != profile.active && std::ranges::find(profile.available, next) != profile.available.end()) return next;
    }
    return {};
}

const char *volumeSymbol(double volume, bool muted) {
    if (muted || volume <= 0.005) return "speaker.slash.fill";
    return volume < 0.34 ? "speaker.wave.1.fill" : volume < 0.67 ? "speaker.wave.2.fill" : "speaker.wave.3.fill";
}

const char *batterySymbol(const BatteryState &battery) {
    if (battery.charging()) return "battery.100.bolt";
    return battery.percent >= 88   ? "battery.100"
           : battery.percent >= 63 ? "battery.75"
           : battery.percent >= 38 ? "battery.50"
           : battery.percent >= 10 ? "battery.25"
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
        append(battery.charging() ? "완충까지 " + time : time + " 남음");
    } else if (battery.charging()) {
        append("충전 중");
    } else if (battery.onAcPower) {
        append("전원 연결됨");
    }
    return out;
}

// ---- Toasts ----

std::vector<uiui::wayland::Rect> toastRects(const std::vector<double> &heights, double width, double limit) {
    std::vector<uiui::wayland::Rect> out;
    double y = 0;
    for (const double height : heights) {
        if (y + height > limit) break;
        out.push_back({0, y, width, height});
        y += height + kToastGap;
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
    const int32_t end = centered ? 0 : gap;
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
