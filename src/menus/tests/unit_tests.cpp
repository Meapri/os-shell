// What the menus show and where, without a compositor.
#include "calculator.hpp"
#include "kit.hpp"
#include "model.hpp"
#include "os_shell/menus/menus.hpp"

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
    EQUAL(found.front().title, "에이전트에게 물어보기: 이 오류를 설명해 줘");
    EQUAL(found.front().id, "이 오류를\n설명해 줘");
    EQUAL(startMenuResults("x", nullptr, 24).size(), 1u);

    std::vector<HyprWindow> windows(3);
    windows[0].address = "0x1", windows[0].appClass = "kitty", windows[0].title = "빌드 로그", windows[0].focusHistoryId = 2;
    windows[1].address = "0x2", windows[1].appClass = "firefox", windows[1].title = "GitHub", windows[1].focusHistoryId = 1;
    windows[2].address = "0x3", windows[2].appClass = "firefox", windows[2].title = "Wayland", windows[2].focusHistoryId = 0;
    CHECK(launcherResults("", windows, &apps).empty());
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
    EQUAL(results.back().title, "에이전트에게 물어보기: 1280 * 1.5");

    std::vector<AgentTask> tasks(4);
    for (size_t i = 0; i < tasks.size(); ++i) {
        tasks[i].id = std::to_string(i);
        tasks[i].prompt = "작업 " + std::to_string(i);
        tasks[i].status = "done";
        tasks[i].createdAtMs = 1000 - int64_t(i);
    }
    tasks[3].status = "running";
    const auto recent = recentEntries(&apps, tasks, 6, 1000 + 5 * 60000);
    EQUAL(recent.size(), 2u); // nothing launched yet
    EQUAL(recent[0].id, "3");
    CHECK(recent[0].running);
    EQUAL(recent[1].id, "0");
    EQUAL(recent[1].detail, "완료 · 5분 전");
}

void quickControls() {
    NetworkState network{true, true, "우리집", 70};
    BluetoothState bluetooth{true, true, {}};
    PowerProfileState profile{"balanced", {"power-saver", "balanced", "performance"}};
    auto tiles = quickTiles(network, bluetooth, false, true, profile);
    CHECK(tiles[TileWifi].active);
    EQUAL(tiles[TileWifi].status, "우리집");
    EQUAL(tiles[TileBluetooth].status, "켜짐");
    CHECK(!tiles[TileDnd].active);
    EQUAL(tiles[TileTheme].status, "라이트");
    EQUAL(tiles[TilePower].status, "균형");
    CHECK(!tiles[TilePower].active);
    bluetooth.devices = {{"00:11:22:33:44:55", "버즈", "audio-headset", true, true, 80}};
    network.ssid.clear();
    tiles = quickTiles(network, bluetooth, true, false, {"performance", profile.available});
    EQUAL(tiles[TileWifi].status, "연결 안 됨");
    EQUAL(tiles[TileBluetooth].status, "버즈");
    CHECK(tiles[TileDnd].active && tiles[TileTheme].active && tiles[TilePower].active);
    EQUAL(tiles[TileTheme].status, "다크");
    tiles = quickTiles({}, {}, false, true, {});
    for (const auto tile : {TileWifi, TileBluetooth, TilePower}) {
        CHECK(!tiles[tile].enabled && !tiles[tile].active);
        EQUAL(tiles[tile].status, "사용할 수 없음");
    }
    CHECK(tiles[TileSettings].enabled);

    EQUAL(nextPowerProfile(profile), "performance");
    EQUAL(nextPowerProfile({"performance", profile.available}), "power-saver");
    EQUAL(nextPowerProfile({"balanced", {"power-saver", "balanced"}}), "power-saver");
    EQUAL(nextPowerProfile({"balanced", {"balanced"}}), "");
    EQUAL(nextPowerProfile({}), "");

    EQUAL(std::string(volumeSymbol(0.5, true)), "speaker.slash.fill");
    EQUAL(std::string(volumeSymbol(0, false)), "speaker.slash.fill");
    EQUAL(std::string(volumeSymbol(1, false)), "speaker.wave.3.fill");

    BatteryState battery;
    battery.available = true;
    battery.percent = 80;
    battery.status = BatteryState::Status::Discharging;
    battery.watts = 10;
    battery.energyWh = 35;
    battery.energyFullWh = 50;
    EQUAL(batteryDetail(battery), "10.0W · 3시간 30분 남음");
    battery.status = BatteryState::Status::Charging;
    EQUAL(batteryDetail(battery), "10.0W · 완충까지 1시간 30분");
    EQUAL(std::string(batterySymbol(battery)), "battery.100.bolt");
    battery.status = BatteryState::Status::Full;
    battery.watts.reset();
    EQUAL(batteryDetail(battery), "완충됨");
    battery.status = BatteryState::Status::NotCharging;
    battery.onAcPower = true;
    EQUAL(batteryDetail(battery), "전원 연결됨");
}

void toasts() {
    CHECK(toastRects({}, 360, 420).empty());
    const auto rects = toastRects({80, 64}, 360, 420);
    EQUAL(rects.size(), 2u);
    CHECK((rects[0] == uiui::wayland::Rect{0, 0, 360, 80}));
    CHECK((rects[1] == uiui::wayland::Rect{0, 80 + kToastGap, 360, 64}));
    // The gap belongs to the window below
    CHECK(rects[0].y + rects[0].height < rects[1].y);
    // Four of the tallest toasts fit; what does not gets no input either
    EQUAL(toastRects({97, 97, 97, 97}, 360, 420).size(), 4u);
    EQUAL(toastRects({200, 200, 200}, 360, 420).size(), 2u);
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
    const Case cases[] = {
        {"bottom", true, true, AnchorBottom, {.top = 0, .right = 0, .bottom = 64, .left = 0}},
        {"bottom", true, false, AnchorBottom | AnchorRight, {.top = 0, .right = 8, .bottom = 64, .left = 0}},
        {"bottom", false, true, AnchorBottom, {.top = 0, .right = 0, .bottom = 8, .left = 0}},
        {"bottom", false, false, AnchorBottom | AnchorRight, {.top = 0, .right = 8, .bottom = 8, .left = 0}},
        {"top", true, true, AnchorTop, {.top = 64, .right = 0, .bottom = 0, .left = 0}},
        {"top", true, false, AnchorTop | AnchorRight, {.top = 64, .right = 8, .bottom = 0, .left = 0}},
        {"top", false, true, AnchorTop, {.top = 8, .right = 0, .bottom = 0, .left = 0}},
        {"top", false, false, AnchorTop | AnchorRight, {.top = 8, .right = 8, .bottom = 0, .left = 0}},
        {"left", true, true, AnchorLeft, {.top = 0, .right = 0, .bottom = 0, .left = 72}},
        {"left", true, false, AnchorBottom | AnchorLeft, {.top = 0, .right = 0, .bottom = 8, .left = 72}},
        {"left", false, true, AnchorLeft, {.top = 0, .right = 0, .bottom = 0, .left = 8}},
        {"left", false, false, AnchorBottom | AnchorLeft, {.top = 0, .right = 0, .bottom = 8, .left = 8}},
        {"right", true, true, AnchorRight, {.top = 0, .right = 72, .bottom = 0, .left = 0}},
        {"right", true, false, AnchorBottom | AnchorRight, {.top = 0, .right = 72, .bottom = 8, .left = 0}},
        {"right", false, true, AnchorRight, {.top = 0, .right = 8, .bottom = 0, .left = 0}},
        {"right", false, false, AnchorBottom | AnchorRight, {.top = 0, .right = 8, .bottom = 8, .left = 0}},
    };
    // To the bar's inner side, which is as far from the screen's edge whether it reserves that or not
    const auto gap = [](const std::string &edge, const Rect &r) {
        return edge == "bottom" ? 744 - (r.y + r.height) : edge == "top" ? r.y - 56 : edge == "left" ? r.x - 64 : 1216 - (r.x + r.width);
    };
    for (const Case &c : cases) {
        const BarPrefs prefs{.edge = c.edge, .autoHide = c.autoHide};
        const bool side = prefs.edge == "left" || prefs.edge == "right";
        const int zone = c.autoHide ? 0 : side ? 64 : 56;
        EQUAL(barClearance(prefs), c.autoHide ? side ? 64 : 56 : 0);
        const auto panel = c.centered ? panels::startMenu({640, 620}) : panels::controlCenter({396, 610});
        const auto config = besideBar(panel, prefs, c.centered);
        EQUAL(config.anchors, c.anchors);
        CHECK(config.margins == c.margins);
        CHECK(config.size == panel.size && config.nameSpace == panel.nameSpace);
        const Rect on = placed(config, prefs.edge, zone);
        EQUAL(gap(prefs.edge, on), 8.0);
        CHECK(on.x >= 8 && on.y >= 8 && on.x + on.width <= 1272 && on.y + on.height <= 792);

        // Toasts stay in their corner, and only leave it for a bar at the top or the right
        const auto toasts = clearOfBar(panels::notifications({360, 420}), prefs);
        EQUAL(toasts.anchors, uint32_t(AnchorTop | AnchorRight));
        EQUAL(toasts.margins.top, c.autoHide && prefs.edge == "top" ? 64 : 8);
        EQUAL(toasts.margins.right, c.autoHide && prefs.edge == "right" ? 72 : 8);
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
        toasts.setRightInset(408);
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
    toasts();
    placement();
    words();
    lazyInitAndCaches(apps);
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures > 0;
}
