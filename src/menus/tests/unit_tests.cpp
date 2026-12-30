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

    std::vector<AgentTask> tasks(4);
    for (size_t i = 0; i < tasks.size(); ++i) {
        tasks[i].id = std::to_string(i);
        tasks[i].prompt = "작업 " + std::to_string(i);
        tasks[i].status = "done";
        tasks[i].createdAtMs = 1000 - int64_t(i);
    }
    tasks[3].status = "running";
    auto task = runningTask(tasks);
    CHECK(task && task->kind == Entry::Kind::Task);
    EQUAL(task->id, "3");
    EQUAL(task->detail, "진행 중");
    tasks[3].currentTool = "read_file";
    EQUAL(runningTask(tasks)->detail, "read_file");
    tasks[1].status = "running";
    task = runningTask(tasks);
    EQUAL(task->id, "1"); // the newest
    EQUAL(task->detail, "외 1개 진행 중");
    tasks[1].status = tasks[3].status = "done";
    CHECK(!runningTask(tasks) && !runningTask({}));
}

void quickControls() {
    NetworkState network{true, true, "우리집", 70};
    BluetoothState bluetooth{true, true, {}};
    auto rows = connections(network, bluetooth, false, {});
    CHECK(rows[Wifi].on);
    EQUAL(rows[Wifi].status, "우리집");
    CHECK(rows[Bluetooth].on);
    EQUAL(rows[Bluetooth].status, "연결 안 됨");
    CHECK(rows[Inbox].on); // notifications come in
    EQUAL(rows[Inbox].status, "새 알림 없음");
    bluetooth.devices = {{"00:11:22:33:44:55", "버즈", "audio-headset", true, true, 80}};
    network.ssid.clear();
    std::vector<Notification> history(1);
    history[0].appName = "배터리";
    EQUAL(connections(network, bluetooth, false, history)[Inbox].status, "배터리");
    history.resize(3);
    rows = connections(network, bluetooth, false, history);
    EQUAL(rows[Wifi].status, "연결 안 됨");
    EQUAL(rows[Bluetooth].status, "버즈");
    EQUAL(rows[Inbox].status, "배터리 외 2개");
    rows = connections(network, bluetooth, true, history);
    CHECK(!rows[Inbox].on);
    EQUAL(rows[Inbox].status, "방해 금지 · 3개");
    EQUAL(connections(network, bluetooth, true, {})[Inbox].status, "방해 금지");
    rows = connections({}, {}, false, {});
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
    EQUAL(std::string(volumeSymbol(1, false)), "speaker.wave.3.fill");

    BatteryState battery;
    EQUAL(std::string(batterySymbol(battery)), "battery.100.bolt"); // a desktop
    battery.available = true;
    battery.percent = 80;
    battery.status = BatteryState::Status::Discharging;
    for (const auto &[percent, name] : {std::pair(100, "battery.100"), std::pair(82, "battery.75"), std::pair(50, "battery.50"), std::pair(20, "battery.25"), std::pair(5, "battery.0")}) {
        battery.percent = percent;
        EQUAL(std::string(batterySymbol(battery)), name);
    }
    battery.percent = 80;
    battery.watts = 10;
    battery.energyWh = 35;
    battery.energyFullWh = 50;
    EQUAL(batteryDetail(battery), "10.0W · 3시간 30분");
    battery.status = BatteryState::Status::Charging;
    EQUAL(batteryDetail(battery), "10.0W · 완충까지 1시간 30분");
    battery.status = BatteryState::Status::Full;
    battery.watts.reset();
    EQUAL(batteryDetail(battery), "완충됨");
    battery.status = BatteryState::Status::NotCharging;
    battery.onAcPower = true;
    EQUAL(batteryDetail(battery), "전원 연결됨");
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

void faderScale() {
    const FaderScale scale{6, 192};
    EQUAL(scale.position(0), 6.0);
    EQUAL(scale.position(1), 198.0);
    EQUAL(scale.position(7), 198.0);
    for (const double value : {0.0, 0.25, 0.5, 1.0}) CHECK(std::abs(scale.valueAt(scale.position(value)) - value) < 1e-9);
    EQUAL(scale.valueAt(-50), 0.0);
    EQUAL(scale.valueAt(900), 1.0);
    EQUAL((FaderScale{6, 0}.valueAt(5)), 0.0);
}

using Rect = uiui::wayland::Rect;

void controlLayouts() {
    for (const bool media : {false, true}) {
        const ControlRows at = controlRows(media);
        EQUAL(at.height, media ? 424.0 : 348.0);
        // From top to bottom, cleanly ordered with zero overlap
        const double edges[] = {at.header, at.bentoRow1, at.bentoRow2, at.brightness, at.volume, at.media, at.inbox, at.height};
        CHECK(std::ranges::is_sorted(edges));
        for (const double edge : {at.header, at.bentoRow1, at.bentoRow2, at.brightness, at.volume, at.media, at.inbox, at.height})
            EQUAL(std::fmod(edge, 4), 0.0);
        // Everything above the player never shifts relative to top; inbox stays anchored to bottom edge
        const ControlRows most = controlRows(true);
        EQUAL(at.volume, most.volume);
        EQUAL(at.height - at.inbox, most.height - most.inbox);
    }
    EQUAL(pageHeight(0, kDetailRow), kPageHeader + kDetailRow + 10.0); // empty note
    EQUAL(pageHeight(3, kDetailRow), kPageHeader + 3 * kDetailRow + 10.0);
    for (const double row : {kDetailRow, kInboxRow}) {
        double before = 0;
        for (size_t rows = 1; rows < 40; ++rows) {
            const double height = pageHeight(rows, row);
            CHECK(height <= kControlHeight && height >= before);
            before = height;
        }
        EQUAL(std::fmod(before - kPageHeader, row), row / 2); // half of one more
    }
}

void startLayouts() {
    EQUAL(kStartWidth, 648.0);
    // Two rows of pins + section title + first row of all apps + partial peek of second row
    const double secondAllRow = kStartField + 6 + 2 * (kAppTileHeight + kStartGap) + 28 + (kAppTileHeight + kStartGap);
    CHECK(kStartCard > secondAllRow + 12 && kStartCard < secondAllRow + kAppTileHeight - 24);
    // Everything that was found is in sight, however much that is
    EQUAL(startResultsHeight(kStartResults), kStartCard);
    EQUAL(startResultsHeight(0), kStartField + 8 + 44 + 10);
    CHECK(startResultsHeight(1) < startResultsHeight(2));
}

void arrowKeys() {
    // 0 1 2 3 / 4 5 and then 6 7 8 9 / 10
    const std::vector<size_t> sections{6, 5};
    const auto step = [&](size_t from, Direction direction) { return int(gridStep(sections, 4, from, direction).value_or(99)); };
    using enum Direction;
    EQUAL(step(1, Down), 5);
    EQUAL(step(3, Down), 5); // the row below is shorter
    EQUAL(step(4, Down), 6); // on to the next section
    EQUAL(step(5, Down), 7);
    EQUAL(step(9, Down), 10);
    EQUAL(step(10, Down), 99);
    EQUAL(step(4, Up), 0);
    EQUAL(step(8, Up), 5);
    EQUAL(step(2, Up), 99);
    EQUAL(step(3, Right), 4); // in reading order
    EQUAL(step(5, Right), 6);
    EQUAL(step(6, Left), 5);
    EQUAL(step(0, Left), 99);
    EQUAL(step(10, Right), 99);
    EQUAL(int(gridStep({0, 3}, 4, 0, Up).value_or(99)), 99); // no pins
    CHECK(!gridStep({}, 4, 0, Down));
}

void toasts() {
    CHECK(toastRects({}, 336).empty());
    const auto rects = toastRects({80, 64}, 336);
    EQUAL(rects.size(), 2u);
    CHECK((rects[0] == uiui::wayland::Rect{0, 0, 336, 80}));
    CHECK((rects[1] == uiui::wayland::Rect{0, 80 + kCardGap, 336, 64}));
    // The gap belongs to the window below
    CHECK(rects[0].y + rects[0].height < rects[1].y);
    // Four of the tallest toasts fit; what does not gets no input either
    CHECK(toastRects({86, 86, 86, 86}, 336).back().y + 86 <= 400); // as many as the service shows at once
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
        bool autoHide, centered;
        uint32_t anchors;
        Margins margins;
    };
    // The bar's own measures
    constexpr int32_t deep = os_shell::bar::barDepth(false), side = os_shell::bar::barDepth(true), end = os_shell::bar::kEndMargin;
    const Case cases[] = {
        {"bottom", true, true, AnchorBottom, {.top = 0, .right = 0, .bottom = deep + 8, .left = 0}},
        {"bottom", true, false, AnchorBottom | AnchorRight, {.top = 0, .right = end, .bottom = deep + 8, .left = 0}},
        {"bottom", false, true, AnchorBottom, {.top = 0, .right = 0, .bottom = 8, .left = 0}},
        {"bottom", false, false, AnchorBottom | AnchorRight, {.top = 0, .right = end, .bottom = 8, .left = 0}},
        {"top", true, true, AnchorTop, {.top = deep + 8, .right = 0, .bottom = 0, .left = 0}},
        {"top", true, false, AnchorTop | AnchorRight, {.top = deep + 8, .right = end, .bottom = 0, .left = 0}},
        {"top", false, true, AnchorTop, {.top = 8, .right = 0, .bottom = 0, .left = 0}},
        {"top", false, false, AnchorTop | AnchorRight, {.top = 8, .right = end, .bottom = 0, .left = 0}},
        {"left", true, true, AnchorLeft, {.top = 0, .right = 0, .bottom = 0, .left = side + 8}},
        {"left", true, false, AnchorBottom | AnchorLeft, {.top = 0, .right = 0, .bottom = end, .left = side + 8}},
        {"left", false, true, AnchorLeft, {.top = 0, .right = 0, .bottom = 0, .left = 8}},
        {"left", false, false, AnchorBottom | AnchorLeft, {.top = 0, .right = 0, .bottom = end, .left = 8}},
        {"right", true, true, AnchorRight, {.top = 0, .right = side + 8, .bottom = 0, .left = 0}},
        {"right", true, false, AnchorBottom | AnchorRight, {.top = 0, .right = side + 8, .bottom = end, .left = 0}},
        {"right", false, true, AnchorRight, {.top = 0, .right = 8, .bottom = 0, .left = 0}},
        {"right", false, false, AnchorBottom | AnchorRight, {.top = 0, .right = 8, .bottom = end, .left = 0}},
    };
    // To the bar's inner side, which is as far from the screen's edge whether it reserves that or not
    const auto gap = [](const std::string &edge, const Rect &r) {
        return edge == "bottom" ? 800 - deep - (r.y + r.height) : edge == "top" ? r.y - deep : edge == "left" ? r.x - side : 1280 - side - (r.x + r.width);
    };
    for (const Case &c : cases) {
        const BarPrefs prefs{.edge = c.edge, .autoHide = c.autoHide};
        const int depth = prefs.edge == "left" || prefs.edge == "right" ? side : deep, zone = c.autoHide ? 0 : depth;
        EQUAL(barClearance(prefs), c.autoHide ? depth : 0);
        const auto panel = c.centered ? panels::startMenu({int32_t(kStartWidth), int32_t(kStartHeight)})
                                      : panels::controlCenter({int32_t(kControlWidth), int32_t(kControlHeight)});
        const auto config = besideBar(panel, prefs, c.centered);
        EQUAL(config.anchors, c.anchors);
        CHECK(config.margins == c.margins);
        CHECK(config.size == panel.size && config.nameSpace == panel.nameSpace);
        const Rect on = placed(config, prefs.edge, zone);
        EQUAL(gap(prefs.edge, on), 8.0);
        CHECK(on.x >= 8 && on.y >= 8 && on.x + on.width <= 1272 && on.y + on.height <= 792);

        // Toasts stay in their corner, and only leave it for a bar at the top or the right
        const auto toasts = clearOfBar(panels::notifications({328, 380}), prefs);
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
    faderScale();
    controlLayouts();
    startLayouts();
    arrowKeys();
    toasts();
    placement();
    words();
    lazyInitAndCaches(apps);
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures > 0;
}
