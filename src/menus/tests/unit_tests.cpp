// What the menus show and where, without a compositor.
#include "calculator.hpp"
#include "kit.hpp"
#include "model.hpp"
#include "os_shell/bar/bar_model.hpp"
#include "os_shell/menus/menus.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <unordered_set>
#include <unistd.h>

using namespace os_shell::menus;
using namespace os_services;
namespace fs = std::filesystem;

namespace {
int checks = 0, failures = 0;

void report(bool ok, const char *file, int line, const std::string &what) {
    ++checks;
    if (ok) return;
    ++failures;
    std::printf("%s:%d: %s\n", file, line, what.c_str());
}
std::string text(const std::string &value) { return "\"" + value + "\""; }
std::string text(const char *value) { return text(std::string(value)); }
std::string text(const std::optional<std::string> &value) { return value ? text(*value) : "nothing"; }
template <typename T> std::string text(const T &value) { return std::to_string(value); }
#define CHECK(condition) report(bool(condition), __FILE__, __LINE__, #condition)
#define EQUAL(actual, expected)                                                                                        \
    do {                                                                                                               \
        const auto a = (actual);                                                                                       \
        report(a == (expected), __FILE__, __LINE__, #actual " is " + text(a) + ", not " + text(expected));             \
    } while (false)

void calculator() {
    EQUAL(calculate("1280 * 1.5"), "1920");
    EQUAL(calculate("=1280*1.5"), "1920");
    EQUAL(calculate("2 + 3 * 4 - 1"), "13");
    EQUAL(calculate("(2 + 3) * 4"), "20");
    EQUAL(calculate("1,280 × 2 ÷ 4"), "640");
    EQUAL(calculate("12x3"), "36");
    EQUAL(calculate("2^3^2"), "512");
    EQUAL(calculate("-2^2"), "-4");
    EQUAL(calculate("2^-1"), "0.5");
    EQUAL(calculate("2*-3"), "-6");
    EQUAL(calculate("15%"), "0.15");
    EQUAL(calculate("200 * 15%"), "30");
    EQUAL(calculate("17 % 5"), "2");
    EQUAL(calculate("0.1 + 0.2"), "0.3");
    EQUAL(calculate("1/3"), "0.333333333333");
    EQUAL(calculate("5 - 5"), "0");
    EQUAL(calculate("0 * -1"), "0");
    EQUAL(calculate("007 + 1"), "8");
    EQUAL(calculate("=42"), "42");
    for (const char *none : {"", " ", "=", "42", "3.14", "abc", "1 +", "+", "*3", "1/0", "0/0", "(1+2", "1+2)", "1..2+1",
                             "2 + a", "1 = 1", "()", "==1", "5 % 0", "x", "9^9^9^9", "한글"})
        CHECK(!calculate(none));
    CHECK(!calculate(std::string(100000, '(') + "1"));
    CHECK(!calculate(std::string(100000, '-') + "1"));
}

struct Directory {
    fs::path path = fs::temp_directory_path() / ("os-shell-menus-" + std::to_string(getpid()));
    Directory() { fs::create_directories(path / "applications"); }
    ~Directory() { fs::remove_all(path); }
    void app(const std::string &id, const std::string &name, const std::string &more = {}) const {
        std::ofstream(path / "applications" / (id + ".desktop"))
            << "[Desktop Entry]\nType=Application\nExec=/bin/true\nName=" << name << "\n" << more << "\n";
    }
};

DesktopAppsService::Options appOptions(const Directory &directory) {
    DesktopAppsService::Options options;
    options.applicationDirs = {(directory.path / "applications").string()};
    options.locale = "ko_KR.UTF-8";
    options.historyPath = (directory.path / "history.json").string();
    options.pinnedPath = (directory.path / "pinned.json").string();
    return options;
}

void lists(const DesktopAppsService &apps) {
    CHECK(startMenuResults("", &apps, 24).empty());
    CHECK(startMenuResults("   ", &apps, 24).empty());
    auto found = startMenuResults("파이어", &apps, 24);
    EQUAL(found.size(), 2u);
    EQUAL(found.front().id, "firefox");
    EQUAL(found.front().title, "파이어폭스");
    EQUAL(found.front().detail, "웹 브라우저");
    CHECK(found.back().kind == Entry::Kind::Agent);
    // 초성, and a syllable that is still being composed
    EQUAL(startMenuResults("ㅍㅇㅇ", &apps, 24).front().id, "firefox");
    EQUAL(startMenuResults("팡", &apps, 24).front().id, "firefox");
    EQUAL(startMenuResults("ㄱㅅㄱ", &apps, 24).front().id, "calculator");
    EQUAL(startMenuResults("e", &apps, 1).size(), 2u);

    // The agent gets what was typed, whatever the apps have to say
    found = startMenuResults("  이 오류를\n설명해 줘 ", &apps, 24);
    EQUAL(found.size(), 1u);
    EQUAL(found.front().title, "AI에게 물어보기: 이 오류를 설명해 줘");
    EQUAL(found.front().id, "이 오류를\n설명해 줘");
    EQUAL(startMenuResults("x", nullptr, 24).size(), 1u);

    std::vector<HyprWindow> windows(3);
    windows[0].address = "0x1", windows[0].appClass = "kitty", windows[0].title = "빌드 로그", windows[0].focusHistoryId = 2;
    windows[1].address = "0x2", windows[1].appClass = "firefox", windows[1].title = "GitHub", windows[1].focusHistoryId = 1;
    windows[2].address = "0x3", windows[2].appClass = "firefox", windows[2].title = "Wayland", windows[2].focusHistoryId = 0;
    // Before anything is typed: where one was before, and not where one is
    const auto open = launcherResults(" ", windows, &apps);
    EQUAL(open.size(), 2u);
    EQUAL(open[0].id, "0x2");
    EQUAL(open[1].id, "0x1");
    EQUAL(launcherResults("", std::vector<HyprWindow>(20, windows[0]), &apps).size(), 5u);
    CHECK(launcherResults("", {}, &apps).empty());
    auto results = launcherResults("파이어폭스", windows, &apps);
    EQUAL(results.size(), 4u); // both windows, the app, the agent
    EQUAL(results[0].id, "0x3"); // the one used last
    EQUAL(results[0].title, "Wayland");
    EQUAL(results[0].detail, "파이어폭스");
    EQUAL(results[0].icon, "firefox");
    CHECK(results[2].kind == Entry::Kind::App);
    CHECK(results[3].kind == Entry::Kind::Agent);
    results = launcherResults("빌드 kitty", windows, &apps);
    EQUAL(results[0].id, "0x1");
    CHECK(launcherResults("빌드 firefox", windows, &apps)[0].kind != Entry::Kind::Window);
    results = launcherResults("1280 * 1.5", windows, &apps);
    CHECK(results[0].kind == Entry::Kind::Calculation);
    EQUAL(results[0].title, "= 1920");
    EQUAL(results[0].id, "1920");
    EQUAL(results.back().title, "AI에게 물어보기: 1280 * 1.5");

    // The agent: what it is at, the newest first, then what it finished within the hour
    constexpr int64_t minute = 60000, now = 1000 * minute;
    std::vector<AgentTask> tasks(5);
    for (size_t i = 0; i < tasks.size(); ++i) {
        tasks[i].id = std::to_string(i);
        tasks[i].prompt = "작업 " + std::to_string(i);
        tasks[i].status = "done";
        tasks[i].createdAtMs = now - 90 * minute;
        tasks[i].finishedAtMs = now - int64_t(12 + 24 * i) * minute; // 12, 36, 60, ... minutes ago
    }
    tasks[0].engine = "claude";
    auto rows = agentRows(tasks, now, 9);
    EQUAL(rows.size(), 2u);
    CHECK(rows[0].kind == Entry::Kind::Task && !rows[0].running);
    EQUAL(rows[0].id, "0");
    EQUAL(rows[0].detail, "Claude, 12분 전에 끝남");
    EQUAL(rows[1].detail, "에이전트, 36분 전에 끝남");
    tasks[1].status = "failed";
    EQUAL(agentRows(tasks, now)[1].detail, "에이전트, 36분 전에 오류로 멈춤");
    tasks[1].status = "cancelled";
    EQUAL(agentRows(tasks, now)[1].detail, "에이전트, 36분 전에 취소됨");
    for (const size_t i : {3u, 4u}) {
        tasks[i].status = "running";
        tasks[i].engine = "codex";
        tasks[i].finishedAtMs = 0;
        tasks[i].createdAtMs = now - int64_t(i == 3 ? 3 * minute : 20);
    }
    rows = agentRows(tasks, now);
    EQUAL(rows.size(), 2u);
    CHECK(rows[0].running && rows[1].running);
    EQUAL(rows[0].id, "4");
    EQUAL(rows[0].detail, "Codex, 방금 시작함");
    EQUAL(rows[1].detail, "Codex, 3분째 작업 중");
    EQUAL(agentRows(tasks, now, 9).size(), 4u);
    CHECK(agentRows({}, now).empty());
}

void quickControls() {
    NetworkState network{true, true, "우리집", 70};
    BluetoothState bluetooth{true, true, {}};
    auto rows = connections(network, bluetooth, false, 0);
    CHECK(rows[Wifi].on);
    EQUAL(rows[Wifi].status, "우리집");
    CHECK(rows[Bluetooth].on);
    EQUAL(rows[Bluetooth].status, "연결 안 됨");
    CHECK(!rows[Quiet].on);
    EQUAL(rows[Quiet].status, "꺼짐");
    bluetooth.devices = {{"00:11:22:33:44:55", "버즈", "audio-headset", true, true, 80}};
    network.ssid.clear();
    rows = connections(network, bluetooth, true, 3);
    EQUAL(rows[Wifi].status, "연결 안 됨");
    EQUAL(rows[Bluetooth].status, "버즈, 80%");
    CHECK(rows[Quiet].on);
    EQUAL(rows[Quiet].status, "켜짐, 알림 3개");
    bluetooth.devices[0].battery = -1;
    EQUAL(connections(network, bluetooth, false, 0)[Bluetooth].status, "버즈");
    bluetooth.devices.push_back({"66:77:88:99:AA:BB", "키보드", "input-keyboard", true, true, 50});
    EQUAL(connections(network, bluetooth, false, 0)[Bluetooth].status, "버즈 외 1대");
    network.wifiEnabled = bluetooth.powered = false;
    rows = connections(network, bluetooth, false, 0);
    for (const auto row : {Wifi, Bluetooth}) {
        CHECK(rows[row].available && !rows[row].on);
        EQUAL(rows[row].status, "꺼짐");
    }
    rows = connections({}, {}, false, 0);
    for (const auto row : {Wifi, Bluetooth}) {
        CHECK(!rows[row].available && !rows[row].on);
        EQUAL(rows[row].status, "사용할 수 없음");
    }

    const auto profiles = powerProfiles({"balanced", {"performance", "balanced", "power-saver"}});
    EQUAL(profiles.size(), 3u);
    EQUAL(profiles[0].title, "절전");
    EQUAL(profiles[2].id, "performance");
    EQUAL(powerProfiles({"balanced", {"power-saver", "balanced"}}).size(), 2u);
    CHECK(powerProfiles({"balanced", {"balanced"}}).empty() && powerProfiles({}).empty()); // nothing to choose

    EQUAL(std::string(volumeSymbol(0.5, true)), "speaker.slash.fill");
    EQUAL(std::string(volumeSymbol(0, false)), "speaker.slash.fill");
    EQUAL(std::string(volumeSymbol(1, false)), "speaker.fill"); // the waves are at the other end

    BatteryState battery;
    EQUAL(batteryTime(battery), "전원 연결됨"); // a desktop
    battery.available = true;
    battery.percent = 80;
    battery.status = BatteryState::Status::Discharging;
    EQUAL(batteryTime(battery), "배터리 사용 중"); // nobody knows for how long
    battery.watts = 10;
    battery.energyWh = 35;
    battery.energyFullWh = 50;
    EQUAL(batteryTime(battery), "3시간 30분 남음");
    battery.energyWh = 30;
    EQUAL(batteryTime(battery), "3시간 남음");
    battery.energyWh = 5;
    EQUAL(batteryTime(battery), "30분 남음");
    battery.energyWh = 35;
    battery.status = BatteryState::Status::Charging;
    EQUAL(batteryTime(battery), "완충까지 1시간 30분");
    battery.watts.reset();
    EQUAL(batteryTime(battery), "충전 중");
    battery.status = BatteryState::Status::Full;
    EQUAL(batteryTime(battery), "완충됨");
    battery.status = BatteryState::Status::NotCharging;
    battery.onAcPower = true;
    EQUAL(batteryTime(battery), "전원 연결됨");
}

void controlDetails() {
    const auto wifi = wifiRows({{"Cafe", "", 40, false}, {"집", "WPA2", 60, true}, {"", "WPA2", 99, false},
                                {"집", "WPA2", 90, false}, {"Office", "WPA3", 75, false}});
    EQUAL(wifi.size(), 3u); // one row per network, none for a hidden one
    EQUAL(wifi[0].id, "집");
    CHECK(wifi[0].active && wifi[0].locked);
    EQUAL(wifi[1].title, "Office");
    EQUAL(wifi[1].status, "75%");
    CHECK(!wifi[2].locked);

    BluetoothState bluetooth{true, true, {{"1", "키보드", "input-keyboard", false, true, -1}, {"2", "버즈", "audio-headset", true, true, 80}}};
    const auto devices = bluetoothRows(bluetooth);
    EQUAL(devices.size(), 2u);
    EQUAL(devices[0].title, "버즈");
    EQUAL(devices[0].status, "배터리 80%");
    EQUAL(devices[0].symbol, "headphones");
    EQUAL(devices[1].symbol, "keyboard.fill");
    bluetooth.powered = false;
    CHECK(bluetoothRows(bluetooth).empty());

    const auto sinks = audioRows(
        R"([{"name":"a.hdmi","description":"TV","properties":{"device.icon_name":"video-display"}},)"
        R"({"name":"a.speaker","description":"Long name","properties":{"node.nick":"Speaker"}},{"index":3}])", "a.speaker\n");
    EQUAL(sinks.size(), 2u);
    EQUAL(sinks[0].symbol, "display");
    EQUAL(sinks[0].title, "TV");
    EQUAL(sinks[1].title, "스피커");
    CHECK(!sinks[0].active && sinks[1].active);
    for (const char *none : {"", "[", "{}", "[]", "[1, null]"}) CHECK(audioRows(none, "a").empty());
}

using Rect = uiui::wayland::Rect;

void controlLayouts() {
    const auto all = controlLayout({});
    EQUAL(all.height, 514.0);
    EQUAL(controlLayout({.media = false}).height, all.height - 94);
    // Every combination runs from top to bottom, and never past the sheet with everything
    for (unsigned bits = 0; bits < 64; ++bits) {
        const ControlParts parts{bool(bits & 1), bool(bits & 2), bool(bits & 4), bool(bits & 8), bool(bits & 16), bool(bits & 32)};
        const auto at = controlLayout(parts);
        const double edges[] = {at.header, at.charge, at.wifi, at.bluetooth, at.quiet, at.brightness, at.volume, at.profiles, at.media, at.position};
        CHECK(std::ranges::is_sorted(edges));
        CHECK(at.height <= all.height);
        // The last thing that is there is as far from the bottom as the first is from the top
        const double last = parts.media ? at.position + 8 : parts.profiles ? at.profiles + 34
                            : parts.volume ? at.volume + 32 : parts.brightness ? at.brightness + 32 : 0;
        if (last > 0) EQUAL(at.height - last, kControlPad);
        else CHECK(at.height > at.quiet);
    }
}

void startLayouts() {
    using enum StartSection;
    EQUAL(startLeft(1280), 124); // the agent's panel begins at 752, a gap of 8 from there
    EQUAL(startLeft(1000), 8);
    // The approved sheet: twelve pins and two tasks
    const std::vector<StartGroup> groups{{Pinned, 12}, {Task, 2}};
    EQUAL(startHeight(groups, 900), kStartPageTop + 2 * kAppTileHeight + kStartSectionGap + kStartSectionTitle + 2 * kStartRow + kStartFoot);
    EQUAL(startHeight(groups, kStartHeight), kStartHeight);
    EQUAL(startHeight({}, 900), kStartPageTop + 4 * kStartRow + kStartFoot); // never less than four results take
    EQUAL(startPageHeight({}), 0.0);
    // The items cover the width between the margins, and one follows the other
    EQUAL(startItem(groups, 0).x, kStartPad);
    EQUAL(startItem(groups, 5).x + startItem(groups, 5).width, kStartWidth - kStartPad);
    EQUAL(startItem(groups, 6).y, kAppTileHeight);
    EQUAL(startItem(groups, 12).y, 2 * kAppTileHeight + kStartSectionGap + kStartSectionTitle);
    EQUAL(startItem(groups, 13).y + kStartRow, startPageHeight(groups));
    CHECK(startItem(groups, 14) == Rect{});
}

void arrowKeys() {
    // 0 ... 5 / 6 7, then 8 / 9, then 10 ... 15 / 16
    const std::vector<StartGroup> groups{{StartSection::Pinned, 8}, {StartSection::Task, 2}, {StartSection::All, 7}};
    const auto step = [&](size_t from, Direction direction) { return int(gridStep(groups, from, direction).value_or(99)); };
    using enum Direction;
    EQUAL(step(1, Down), 7);
    EQUAL(step(4, Down), 7); // the row below is shorter
    EQUAL(step(7, Down), 8); // on to the next section
    EQUAL(step(8, Down), 9);
    EQUAL(step(9, Down), 10);
    EQUAL(step(15, Down), 16);
    EQUAL(step(16, Down), 99);
    EQUAL(step(12, Up), 9);
    EQUAL(step(8, Up), 6);
    EQUAL(step(6, Up), 0);
    EQUAL(step(2, Up), 99);
    EQUAL(step(5, Right), 6); // in reading order
    EQUAL(step(7, Right), 8);
    EQUAL(step(10, Left), 9);
    EQUAL(step(0, Left), 99);
    EQUAL(step(16, Right), 99);
    EQUAL(int(gridStep({{StartSection::Pinned, 0}, {StartSection::All, 3}}, 0, Up).value_or(99)), 99); // no pins
    CHECK(!gridStep({}, 0, Down));
}

// Where the compositor puts a surface on a 1280x800 output of which `zone` is reserved at the bar's edge
uiui::wayland::Rect placed(const uiui::wayland::LayerConfig &config, const std::string &edge, int zone) {
    using namespace uiui::wayland;
    const double left = edge == "left" ? zone : 0, top = edge == "top" ? zone : 0;
    const double right = 1280 - (edge == "right" ? zone : 0), bottom = 800 - (edge == "bottom" ? zone : 0);
    const double width = config.size.width, height = config.size.height;
    const auto along = [](bool near, bool far, double from, double to, double size, double before, double after) {
        return near ? from + before : far ? to - after - size : (from + to - size) / 2;
    };
    const Margins &m = config.margins;
    return {along(config.anchors & AnchorLeft, config.anchors & AnchorRight, left, right, width, m.left, m.right),
            along(config.anchors & AnchorTop, config.anchors & AnchorBottom, top, bottom, height, m.top, m.bottom), width, height};
}

void placement() {
    using namespace uiui::wayland;
    struct Case {
        const char *edge;
        bool autoHide;
        BarEnd end;
        uint32_t anchors;
        Margins margins;
    };
    using enum BarEnd;
    // The bar's own measures
    constexpr int32_t deep = os_shell::bar::barDepth(false), side = os_shell::bar::barDepth(true);
    const Case cases[] = {
        {"bottom", true, Start, AnchorBottom | AnchorLeft, {.top = 0, .right = 0, .bottom = deep + 8, .left = 8}},
        {"bottom", true, End, AnchorBottom | AnchorRight, {.top = 0, .right = 8, .bottom = deep + 8, .left = 0}},
        {"bottom", false, Start, AnchorBottom | AnchorLeft, {.top = 0, .right = 0, .bottom = 8, .left = 8}},
        {"bottom", false, End, AnchorBottom | AnchorRight, {.top = 0, .right = 8, .bottom = 8, .left = 0}},
        {"top", true, Start, AnchorTop | AnchorLeft, {.top = deep + 8, .right = 0, .bottom = 0, .left = 8}},
        {"top", true, End, AnchorTop | AnchorRight, {.top = deep + 8, .right = 8, .bottom = 0, .left = 0}},
        {"top", false, Start, AnchorTop | AnchorLeft, {.top = 8, .right = 0, .bottom = 0, .left = 8}},
        {"top", false, End, AnchorTop | AnchorRight, {.top = 8, .right = 8, .bottom = 0, .left = 0}},
        {"left", true, Start, AnchorTop | AnchorLeft, {.top = 8, .right = 0, .bottom = 0, .left = side + 8}},
        {"left", true, End, AnchorBottom | AnchorLeft, {.top = 0, .right = 0, .bottom = 8, .left = side + 8}},
        {"left", false, Start, AnchorTop | AnchorLeft, {.top = 8, .right = 0, .bottom = 0, .left = 8}},
        {"left", false, End, AnchorBottom | AnchorLeft, {.top = 0, .right = 0, .bottom = 8, .left = 8}},
        {"right", true, Start, AnchorTop | AnchorRight, {.top = 8, .right = side + 8, .bottom = 0, .left = 0}},
        {"right", true, End, AnchorBottom | AnchorRight, {.top = 0, .right = side + 8, .bottom = 8, .left = 0}},
        {"right", false, Start, AnchorTop | AnchorRight, {.top = 8, .right = 8, .bottom = 0, .left = 0}},
        {"right", false, End, AnchorBottom | AnchorRight, {.top = 0, .right = 8, .bottom = 8, .left = 0}},
    };
    // To the bar's inner side, which is as far from the screen's edge whether it reserves that or not
    const auto gap = [](const std::string &edge, const Rect &r) {
        return edge == "bottom" ? 800 - deep - (r.y + r.height) : edge == "top" ? r.y - deep : edge == "left" ? r.x - side : 1280 - side - (r.x + r.width);
    };
    for (const Case &c : cases) {
        const BarPrefs prefs{.edge = c.edge, .autoHide = c.autoHide};
        const int depth = prefs.edge == "left" || prefs.edge == "right" ? side : deep, zone = c.autoHide ? 0 : depth;
        EQUAL(barClearance(prefs), c.autoHide ? depth : 0);
        const auto panel = c.end == Start ? panels::startMenu({int32_t(kStartWidth), int32_t(kStartHeight)})
                                          : panels::controlCenter({int32_t(kControlWidth), int32_t(controlLayout({}).height)});
        const auto config = besideBar(panel, prefs, c.end);
        EQUAL(config.anchors, c.anchors);
        CHECK(config.margins == c.margins);
        CHECK(config.size == panel.size && config.nameSpace == panel.nameSpace);
        const Rect on = placed(config, prefs.edge, zone);
        EQUAL(gap(prefs.edge, on), 8.0);
        CHECK(on.x >= 8 && on.y >= 8 && on.x + on.width <= 1272 && on.y + on.height <= 792);

        // Toasts stay in their corner, and only leave it for a bar at the top or the right
        const auto toasts = clearOfBar(panels::notifications({360, 380}), prefs);
        EQUAL(toasts.anchors, uint32_t(AnchorTop | AnchorRight));
        EQUAL(toasts.margins.top, c.autoHide && prefs.edge == "top" ? deep + 8 : 8);
        EQUAL(toasts.margins.right, c.autoHide && prefs.edge == "right" ? side + 8 : 8);
        CHECK(gap(prefs.edge, placed(toasts, prefs.edge, zone)) >= 8);
    }
}

void words() {
    EQUAL(oneLine("  a \n\t b  "), "a b");
    EQUAL(oneLine(" \n"), "");
    EQUAL(firstLetter("firefox"), "F");
    EQUAL(firstLetter(" 계산기"), "계");
    EQUAL(firstLetter(""), "?");
    EQUAL(ago(1000, 1000), "방금 전");
    EQUAL(ago(5000, 1000), "방금 전"); // a clock that was set back
    EQUAL(ago(0, 3 * 3600 * 1000), "3시간 전");
    EQUAL(ago(0, 49 * 3600 * 1000), "2일 전");
}

void lazyInitAndCaches(DesktopAppsService &apps) {
    // Lazy panels never touch WaylandApp or Vulkan Device during construction or pre-open calls.
    alignas(uiui::wayland::WaylandApp) unsigned char dummyAppStorage[sizeof(uiui::wayland::WaylandApp)]{};
    auto &dummyApp = *reinterpret_cast<uiui::wayland::WaylandApp *>(dummyAppStorage);
    os_shell::ShellContext context{dummyApp, nullptr, {}, {}};
    context.services.apps = &apps;

    {
        os_shell::StartMenuPanel start(context);
        os_shell::LauncherPanel launcher(context);
        os_shell::ControlCenterPanel control(context);
        os_shell::NotificationsPanel toasts(context);
        os_shell::SessionMenuPanel session(context);

        CHECK(start.host() == nullptr);
        CHECK(launcher.host() == nullptr);
        CHECK(control.host() == nullptr);
        CHECK(toasts.host() == nullptr);
        CHECK(session.host() == nullptr);

        CHECK(!start.isVisible());
        CHECK(!launcher.isVisible());
        CHECK(!control.isVisible());
        CHECK(!toasts.isVisible());
        CHECK(!session.isVisible());

        // Pre-open appearance, inset, close, and shutdown calls must be 100% null-safe and stay lazy.
        for (os_shell::PanelInterface *panel : std::initializer_list<os_shell::PanelInterface *>{
                 &start, &launcher, &control, &toasts, &session}) {
            panel->setAppearance(false);
            panel->setAppearance(true);
            panel->setVisible(false);
        }
        start.close();
        launcher.close();
        control.close();
        session.close();
        toasts.setRightInset(372);
        toasts.setRightInset(0);
        toasts.setVisible(true);

        CHECK(start.host() == nullptr);
        CHECK(launcher.host() == nullptr);
        CHECK(control.host() == nullptr);
        CHECK(toasts.host() == nullptr);
        CHECK(session.host() == nullptr);

        for (os_shell::PanelInterface *panel : std::initializer_list<os_shell::PanelInterface *>{
                 &start, &launcher, &control, &toasts, &session}) {
            panel->shutdown();
            // Post-shutdown calls must also be null-safe.
            panel->setAppearance(false);
            CHECK(!panel->isVisible());
        }
        CHECK(start.host() == nullptr);
        CHECK(launcher.host() == nullptr);
        CHECK(control.host() == nullptr);
        CHECK(toasts.host() == nullptr);
        CHECK(session.host() == nullptr);
    }

    // IconCache LRU cap and selective pruneExcept() keep pinned ids warm while evicting others.
    IconCache cache(context, 3);
    EQUAL(cache.capacity(), size_t(3));
    EQUAL(cache.size(), size_t(0));
    (void)cache.app("firefox", 40, 1.0);
    (void)cache.app("calculator", 40, 1.0);
    (void)cache.app("kitty", 40, 1.0);
    EQUAL(cache.size(), size_t(3));
    // Touch firefox to keep it MRU, then insert editor -> evicts LRU (calculator).
    (void)cache.app("firefox", 40, 1.0);
    (void)cache.app("editor", 40, 1.0);
    EQUAL(cache.size(), size_t(3));
    cache.pruneExcept(std::unordered_set<std::string>{"firefox", "kitty"});
    EQUAL(cache.size(), size_t(2));
    cache.clear();
    EQUAL(cache.size(), size_t(0));
}
} // namespace

int main() {
    Directory directory;
    directory.app("firefox", "Firefox", "Name[ko]=파이어폭스\nGenericName[ko]=웹 브라우저\nCategories=Network;WebBrowser;");
    directory.app("calculator", "Calculator", "Name[ko]=계산기\nCategories=Utility;");
    directory.app("kitty", "kitty", "Categories=System;TerminalEmulator;");
    directory.app("editor", "Text Editor");
    DesktopAppsService apps(appOptions(directory));
    apps.start();
    EQUAL(apps.apps().size(), 4u);
    calculator();
    lists(apps);
    quickControls();
    controlDetails();
    controlLayouts();
    startLayouts();
    arrowKeys();
    placement();
    words();
    lazyInitAndCaches(apps);
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures > 0;
}
