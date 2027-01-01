// Runs inside its own Hyprland (nested.sh) with a private bus.
#include "agentd.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <map>

using namespace os_services;

namespace {

struct Desktop final : Service {
    Reactor reactor;
    ProcessRunner runner{reactor};
    EventLoop loop;
    HyprlandService hypr;
    std::string failure;

    const char* name() const override { return "clients"; }
    int fd() const override { return reactor.fd(); }
    void dispatch() override { reactor.dispatch(); }

    Desktop() {
        // Never against the real desktop
        if (paths::runtimeDir().find("/os-nested-") == std::string::npos) {
            std::cerr << "run me through nested.sh\n";
            exit(1);
        }
        loop.add(*this);
        loop.add(hypr);
        hypr.actionFailed.connect([this](const std::string& e) { failure += e + "\n"; });
        CHECK(hypr.start());
        CHECK(loop.runUntil([&] { return hypr.ready(); }, 3000));
    }
    static std::string client() { return OS_SERVICES_TEST_WINDOW; }
    int spawn(const std::string& app, const std::string& color, bool blink = false) {
        std::vector<std::string> argv{client(), app, app + " 창", color};
        if (blink) argv.push_back("blink");
        return runner.run(argv, [](const ProcessResult&) {});
    }
    const HyprWindow* of(const std::string& app) const {
        for (const HyprWindow& w : hypr.windows()) if (w.appClass == app) return &w;
        return nullptr;
    }
    // Opens a window and returns its address
    std::string open(const std::string& app, const std::string& color = "336699", bool blink = false) {
        spawn(app, color, blink);
        CHECK(until([&] { return of(app) && of(app)->width > 0; }));
        return of(app) ? of(app)->address : "";
    }
    bool until(const std::function<bool()>& done, int timeout = 3000) { return loop.runUntil(done, timeout); }
    void noErrors() {
        loop.runFor(150);
        CHECK_EQ(failure, "");
    }
};

struct Shot {
    ImagePtr image;
    std::string error;
    std::array<int, 4> at(double x, double y) const {
        if (!image) return {-1, -1, -1, -1};
        const uint8_t* p = &image->pixels[(size_t(y * image->height) * image->width + size_t(x * image->width)) * 4];
        return {p[0], p[1], p[2], p[3]};
    }
};
bool is(const std::array<int, 4>& pixel, int r, int g, int b) {
    return std::abs(pixel[0] - r) < 4 && std::abs(pixel[1] - g) < 4 && std::abs(pixel[2] - b) < 4 && pixel[3] == 255;
}

Shot shoot(Desktop& d, ScreencopyService& s, const CaptureTarget& target, int w = 0, int h = 0) {
    Shot shot;
    bool done = false;
    s.capture(target, [&](ImagePtr image, const std::string& error) { shot = {image, error}; done = true; }, w, h);
    CHECK(d.until([&] { return done; }));
    if (!shot.image) std::cerr << "    capture: " << shot.error << "\n";
    return shot;
}

} // namespace

TEST(hyprland_windows_and_workspaces) {
    Desktop d;
    const std::string a = d.open("app.a"), b = d.open("app.b");
    CHECK(d.until([&] { return d.hypr.activeWindow() && d.hypr.activeWindow()->address == b; }));
    CHECK_EQ(d.hypr.window(a)->title, "app.a 창");
    CHECK(d.hypr.focusWindow(a));
    CHECK(d.until([&] { return d.hypr.activeWindow() && d.hypr.activeWindow()->address == a; }));
    CHECK(d.hypr.moveWindowToWorkspace(b, 3));
    CHECK(d.until([&] { return d.hypr.userWorkspaces()[2].windows == 1 && d.hypr.windowsOn(3).size() == 1; }));
    CHECK_EQ(d.hypr.focusedWorkspace(), 1); // stayed here
    CHECK(d.hypr.focusWorkspace(3));
    CHECK(d.until([&] { return d.hypr.userWorkspaces()[2].focused && d.hypr.activeWindow() && d.hypr.activeWindow()->address == b; }));
    CHECK(d.hypr.moveWindowToWorkspace(a, 90));
    CHECK(d.until([&] { return d.hypr.agentSpaces().size() == 1 && d.hypr.agentSpaces()[0].id == 90; }));
    CHECK(d.hypr.window(a)->onAgentSpace());
    CHECK_EQ(d.hypr.userWorkspaces()[0].windows, 0); // agent windows are not the user's
    CHECK(d.hypr.bringToCurrentSpace(a));
    CHECK(d.until([&] { return d.hypr.window(a)->workspaceId == 3 && d.hypr.window(a)->floating; }));
    CHECK(d.hypr.closeWindow(b));
    CHECK(d.until([&] { return !d.of("app.b"); }));
    CHECK(d.hypr.window(a)); // only that one
    CHECK(!d.hypr.closeWindow("0xdead"));
    CHECK(!d.hypr.focusWorkspace(0));
    d.loop.runFor(300);
    int changes = 0;
    d.hypr.changed.connect([&] { changes++; });
    d.hypr.update();
    d.loop.runFor(200);
    CHECK_EQ(changes, 0); // read again, nothing new
    d.hypr.setLayout("dwindle");
    CHECK(d.until([&] { return d.hypr.layout() == "dwindle"; }));
    d.noErrors();
}

TEST(hyprland_snap) {
    Desktop d;
    const std::string a = d.open("app.a");
    CHECK(d.hypr.toggleFloating(a));
    CHECK(d.until([&] { return d.hypr.window(a)->floating; }));
    d.loop.runFor(200);
    const HyprWindow before = *d.hypr.window(a);
    d.hypr.setReserved({.bottom = 80});
    const auto near = [](int value, int wanted) { return std::abs(value - wanted) <= 2; };
    const auto at = [&](int x, int y, int w, int h) {
        const HyprWindow* p = d.hypr.window(a);
        const bool ok = p && near(p->x, x) && near(p->y, y) && near(p->x + p->width, x + w) && near(p->y + p->height, y + h);
        return ok;
    };
    const auto snapped = [&](const char* zone, int x, int y, int w, int h) {
        CHECK(d.hypr.snapWindow(zone));
        const bool ok = d.until([&] { return at(x, y, w, h); }, 1500);
        CHECK(ok);
        const HyprWindow* p = d.hypr.window(a);
        if (!ok && p) std::cerr << "    " << zone << ": " << p->x << "," << p->y << " " << p->width << "x" << p->height << "\n";
    };
    snapped("left", 0, 0, 960, 1000);
    snapped("right", 960, 0, 960, 1000);
    snapped("top-left", 0, 0, 960, 500);
    snapped("bottom-right", 960, 500, 960, 500);
    snapped("maximize", 0, 0, 1920, 1080); // no bar with an exclusive zone here
    CHECK(d.hypr.window(a)->maximized);
    CHECK(d.hypr.snapWindow(SnapZone::Restore)); // first back to the snap, then to the original place
    CHECK(d.until([&] { return at(960, 500, 960, 500) && !d.hypr.window(a)->maximized; }));
    CHECK(d.hypr.snapWindow(SnapZone::Restore));
    CHECK(d.until([&] { return at(before.x, before.y, before.width, before.height); }));
    CHECK(!d.hypr.snapWindow("sideways"));
    d.noErrors();
}

TEST(hyprland_park_and_show_desktop) {
    Desktop d;
    const std::string a = d.open("app.a"), b = d.open("app.b");
    CHECK(d.hypr.parkToBubble(a));
    CHECK(d.until([&] { return d.hypr.bubbleWindows().size() == 1 && d.hypr.window(a)->parked(); }));
    CHECK(d.hypr.unparkBubble(a, true));
    CHECK(d.until([&] { return !d.hypr.window(a)->parked() && d.hypr.window(a)->floating && d.hypr.window(a)->workspaceId == 1; }));
    CHECK(d.hypr.parkToBubble(a));
    CHECK(d.until([&] { return d.hypr.window(a)->parked(); }));
    CHECK(d.hypr.unparkBubble(a, false));
    CHECK(d.until([&] { return !d.hypr.window(a)->parked() && !d.hypr.window(a)->floating; }));
    CHECK(d.hypr.parkToBubble(a));
    CHECK(d.until([&] { return d.hypr.window(a)->parked(); }));
    CHECK(d.hypr.parkToBubble(b));
    CHECK(d.until([&] { return d.hypr.bubbleWindows().size() == 2; }));
    CHECK(d.hypr.activeWindow() == nullptr);
    CHECK(d.hypr.popLastBubble()); // the last in is the first out
    CHECK(d.until([&] { return !d.hypr.window(b)->parked(); }));
    CHECK(d.hypr.window(a)->parked());
    CHECK(d.hypr.focusWindow(a)); // a click in the taskbar
    CHECK(d.until([&] { return !d.hypr.window(a)->parked() && d.hypr.activeWindow() && d.hypr.activeWindow()->address == a; }));

    CHECK(d.hypr.toggleShowDesktop());
    CHECK(d.until([&] { return d.hypr.windowsOn(1).empty(); }));
    CHECK(d.hypr.window(a)->peeked() && d.hypr.window(b)->peeked());
    CHECK(d.hypr.toggleShowDesktop());
    CHECK(d.until([&] { return d.hypr.windowsOn(1).size() == 2; }));
    d.noErrors();
}

TEST(hyprland_launch_modes) {
    Desktop d;
    DesktopApp app;
    app.id = "app.tile";
    app.exec = Desktop::client();
    CHECK(d.hypr.launch(app, {Desktop::client(), "app.tile", "it's \"quoted\" $HOME", "ff0000"}, LaunchMode::Tiled));
    CHECK(d.until([&] { return d.of("app.tile"); }));
    CHECK(!d.of("app.tile")->floating);
    CHECK_EQ(d.of("app.tile")->title, "it's \"quoted\" $HOME");
    app.id = "app.float";
    CHECK(d.hypr.launch(app, {Desktop::client(), "app.float", "t", "00ff00"}, LaunchMode::Floating));
    CHECK(d.until([&] { return d.of("app.float") && d.of("app.float")->floating; }));
    // One that is already running opens the window from another process
    app.id = "app.single";
    CHECK(d.hypr.launch(app, {"true"}, LaunchMode::Floating));
    d.spawn("app.single", "0000ff");
    CHECK(d.until([&] { return d.of("app.single") && d.of("app.single")->floating; }));
    d.noErrors();
}

TEST(toplevel_service) {
    Desktop d;
    ToplevelService t;
    d.loop.add(t);
    const std::string a = d.open("app.a");
    CHECK(t.start());
    CHECK(d.until([&] { return t.ready() && t.byAddress(a); })); // opened before
    int opened = 0, closed = 0;
    t.opened.connect([&](const Toplevel&) { opened++; });
    t.closed.connect([&](uint32_t) { closed++; });
    const std::string b = d.open("app.b");
    CHECK(d.until([&] { return t.byAddress(b) && t.active() == t.byAddress(b); }));
    CHECK_EQ(opened, 1);
    CHECK_EQ(t.byAddress(b)->title, "app.b 창");
    CHECK_EQ(t.byAddress(b)->appId, "app.b");
    const uint32_t ia = t.byAddress(a)->id, ib = t.byAddress(b)->id;
    CHECK(t.activate(ia));
    CHECK(d.until([&] { return t.active() && t.active()->id == ia && d.hypr.activeWindow() && d.hypr.activeWindow()->address == a; }));
    CHECK(t.setMaximized(ia, true));
    CHECK(d.until([&] { return t.window(ia)->maximized; }));
    CHECK(t.setMaximized(ia, false));
    CHECK(d.until([&] { return !t.window(ia)->maximized; }));
    CHECK(t.setFullscreen(ia, true));
    CHECK(d.until([&] { return t.window(ia)->fullscreen && d.hypr.window(a)->fullscreen; }));
    CHECK(t.setFullscreen(ia, false));
    CHECK(d.until([&] { return !t.window(ia)->fullscreen; }));
    CHECK(t.setMinimized(ia, true));
    CHECK(d.until([&] { return d.hypr.window(a)->parked(); }));
    d.loop.runFor(300);
    d.loop.resetCounters();
    d.loop.runFor(2000);
    CHECK_EQ(d.loop.wakeups(), 0u);
    CHECK(t.close(ib));
    CHECK(d.until([&] { return closed == 1 && !t.window(ib); }));
    CHECK(!d.of("app.b"));
    CHECK(!t.close(ib));
    d.noErrors();
}

TEST(screencopy_single_shots) {
    Desktop d;
    ScreencopyService s;
    d.loop.add(s);
    CHECK(!s.connected());
    d.open("app.red", "ff2000");
    const std::string blue = d.open("app.blue", "0040ff"), green = d.open("app.green", "20c040");
    CHECK(d.hypr.moveWindowToWorkspace(blue, 90));
    CHECK(d.hypr.moveWindowToWorkspace(green, 91));
    CHECK(d.until([&] { return d.hypr.agentSpaces().size() == 2; }));
    d.hypr.focusWorkspace(1);
    d.loop.runFor(400);
    const HyprWindow red = *d.of("app.red");
    // Not the center: the pointer is there, and headless outputs draw it into the picture
    const double x = (red.x + red.width * 0.25) / 1920, y = (red.y + red.height * 0.75) / 1080;

    const Shot output = shoot(d, s, CaptureTarget::ofOutput("T1"));
    REQUIRE(output.image);
    CHECK_EQ(output.image->width, 1920);
    CHECK_EQ(output.image->height, 1080);
    CHECK(is(output.at(x, y), 255, 32, 0)); // R, G, B and not B, G, R
    const Shot small = shoot(d, s, CaptureTarget::ofOutput(), 480, 480);
    REQUIRE(small.image);
    CHECK_EQ(small.image->width, 480);
    CHECK_EQ(small.image->height, 270);
    const Shot region = shoot(d, s, CaptureTarget::ofRegion("T1", red.x + 10, red.y + 10, 64, 32));
    REQUIRE(region.image);
    CHECK_EQ(region.image->width, 64);
    CHECK_EQ(region.image->height, 32);
    CHECK(is(region.at(0.5, 0.5), 255, 32, 0));

    // Agent Spaces are not on any screen
    const HyprWindow hidden = *d.hypr.window(blue);
    const Shot agent = shoot(d, s, CaptureTarget::ofWorkspace(90, true));
    REQUIRE(agent.image);
    CHECK_EQ(agent.image->width, 1920);
    CHECK(is(agent.at((hidden.x + hidden.width / 2.0) / 1920, (hidden.y + hidden.height / 2.0) / 1080), 0, 64, 255));
    CHECK(is(shoot(d, s, CaptureTarget::ofWindow(d.hypr.window(green)->stableId)).at(0.5, 0.5), 32, 192, 64));
    CHECK_EQ(d.hypr.focusedWorkspace(), 1); // capturing moved nothing

    CHECK(!shoot(d, s, CaptureTarget::ofWorkspace(97)).image);
    CHECK(!shoot(d, s, CaptureTarget::ofOutput("DP-9")).image);
    CHECK(!shoot(d, s, CaptureTarget::ofWindow("nothing")).image);
    CHECK(d.until([&] { return !s.connected(); }, 1000)); // nothing left running
}

// What Mission Control does: pictures of every window at once. Some are on hidden workspaces, some are
// scrolled out of view, which Hyprland never draws, and some close meanwhile.
TEST(screencopy_storm_of_windows) {
    Desktop d;
    ScreencopyService s;
    d.loop.add(s);
    std::vector<std::string> addresses;
    for (int i = 0; i < 12; i++) {
        if (i >= 6 && i % 2 == 0) {
            const int workspace = i / 2 - 1; // 2, 3 and 4 with two each
            d.hypr.focusWorkspace(workspace);
            CHECK(d.until([&] { return d.hypr.focusedWorkspace() == workspace; }));
        }
        addresses.push_back(d.open("storm" + std::to_string(i), i % 2 ? "c02020" : "20c040"));
    }
    d.loop.runFor(200);
    std::map<std::string, std::string> replies; // address -> error
    int asked = 0, answered = 0, right = 0;
    const auto ask = [&](size_t i) {
        const HyprWindow* window = d.hypr.window(addresses[i]);
        if (!window) return;
        asked++;
        s.capture(CaptureTarget::ofWindow(window->stableId), [&, i](ImagePtr image, const std::string& error) {
            answered++;
            replies[addresses[i]] = error;
            if (image) right += i % 2 ? is(Shot{image, ""}.at(0.5, 0.5), 192, 32, 32) : is(Shot{image, ""}.at(0.5, 0.5), 32, 192, 64);
        }, 480, 320);
    };
    const auto inSight = [&](const std::string& address) {
        const HyprWindow* window = d.hypr.window(address);
        return window && window->x < 1920 && window->x + window->width > 0;
    };
    const int seen = int(std::count_if(addresses.begin(), addresses.end(), inSight));
    std::cout << "    " << seen << " of 12 windows in sight\n";
    CHECK(seen >= 7 && seen < 12);
    const auto begin = std::chrono::steady_clock::now();
    for (size_t i = 0; i < 12; i++) ask(i);
    CHECK(d.until([&] { return right == seen; }, 1400));
    std::cout << "    their pictures after " << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count() << " ms\n";
    CHECK(d.until([&] { return answered == asked; }));
    for (const std::string& address : addresses) CHECK_EQ(replies[address], inSight(address) ? "" : "timed out");

    asked = answered = right = 0;
    for (size_t i = 6; i < 12; i++) ask(i);
    for (size_t i = 6; i < 12; i += 2) d.hypr.closeWindow(addresses[i]);
    CHECK(d.until([&] { return answered == asked; }, 4000));
    CHECK(right >= 3);
    d.loop.runFor(300);
    CHECK_EQ(answered, 6); // each of them once
    CHECK(!s.connected());
    d.noErrors();
}

// Hyprland tells about a reload before the monitors have changed
TEST(hyprland_scale_after_a_reload) {
    Desktop d;
    const auto scale = [&] {
        for (const HyprMonitor& monitor : d.hypr.monitors()) if (monitor.name == "T1") return monitor.scale;
        return 0.0;
    };
    CHECK_EQ(scale(), 1.0);
    const std::string file = paths::runtimeDir() + "/../hyprland.lua";
    std::ostringstream text;
    text << std::ifstream(file).rdbuf();
    std::string config = text.str();
    const size_t at = config.find("scale = 1 ");
    REQUIRE(at != std::string::npos);
    std::ofstream(file) << config.replace(at, 10, "scale = 1.5 ");
    d.runner.run({"hyprctl", "reload"}, [](const ProcessResult&) {});
    CHECK(d.until([&] { return scale() == 1.5; }));
    d.noErrors();
}

TEST(screencopy_preview_costs_nothing_when_closed) {
    Desktop d;
    ScreencopyService s;
    d.loop.add(s);
    const std::string blink = d.open("app.blink", "ff0000", true);
    CHECK(d.hypr.moveWindowToWorkspace(blink, 90));
    CHECK(d.until([&] { return d.hypr.agentSpaces().size() == 1; }));
    int frames = 0;
    ImagePtr last;
    std::string error;
    s.previewFrame.connect([&](ImagePtr image) { frames++; last = image; });
    s.previewFailed.connect([&](const std::string& e) { error = e; });
    s.setPreview(CaptureTarget::ofWorkspace(90, true), 640, 360, 10);
    d.loop.runFor(500);
    CHECK_EQ(s.framesRequested(), 0u); // set, but not visible
    CHECK(!s.connected());

    s.setPreviewVisible(true);
    d.loop.runFor(2000);
    std::cout << "    " << frames << " frames in 2 s at a limit of 10 a second\n";
    CHECK(frames >= 8 && frames <= 22);
    REQUIRE(last);
    CHECK_EQ(last->width, 640);
    CHECK_EQ(last->height, 360);
    s.setPreviewVisible(false);
    const uint64_t requested = s.framesRequested();
    const int seen = frames;
    d.loop.runFor(400);
    d.loop.resetCounters();
    d.loop.runFor(2000);
    CHECK_EQ(s.framesRequested(), requested);
    CHECK_EQ(frames, seen);
    CHECK_EQ(d.loop.wakeups(), 0u); // while the window keeps blinking
    CHECK(!s.connected());

    // Something that stands still is sent once
    d.hypr.closeWindow(blink);
    CHECK(d.until([&] { return !d.of("app.blink"); }));
    const std::string still = d.open("app.still", "00ff00");
    CHECK(d.hypr.moveWindowToWorkspace(still, 91));
    CHECK(d.until([&] { return d.hypr.window(still)->workspaceId == 91; }));
    s.setPreview(CaptureTarget::ofWorkspace(91, true), 640, 360, 30);
    s.setPreviewVisible(true);
    CHECK(d.until([&] { return frames > seen; }));
    d.loop.runFor(500);
    d.loop.runFor(500);
    const int settled = frames;
    const uint64_t received = s.framesReceived();
    d.loop.resetCounters();
    d.loop.runFor(2000);
    std::cout << "    still picture: " << frames - settled << " new frames, " << s.framesReceived() - received
              << " looks, " << d.loop.wakeups() << " wakeups in 2 s\n";
    CHECK_EQ(frames, settled);
    CHECK(s.framesReceived() - received <= 5);
    CHECK_EQ(error, "");
    // It wakes up again when something happens
    d.hypr.moveWindowToWorkspace(d.open("app.more", "ff00ff"), 91);
    CHECK(d.until([&] { return frames > settled; }, 1500));
}

TEST(qt_application_in_the_tray) {
    if (!fileExists("/usr/bin/qml6")) {
        std::cout << "skipped: no qml6\n";
        exit(77);
    }
    Desktop d;
    SniTrayService tray(BusRole::ActiveShell);
    d.loop.add(tray);
    CHECK(tray.start());
    CHECK(d.until([&] { return tray.isWatcher(); }));
    std::string printed;
    ProcessOptions o;
    o.env = {"QT_QPA_PLATFORM=wayland", "QT_LOGGING_RULES=qml=true", "QT_FORCE_STDERR_LOGGING=1", "QT_QPA_PLATFORMTHEME=", "QT_LOGGING_TO_CONSOLE=1"};
    const int app = d.runner.stream({"sh", "-c", "exec qml6 " OS_SERVICES_TEST_DIR "/tray.qml 2>&1"},
                                    [&](std::string_view l) { printed += std::string(l) + "\n"; }, {}, o);
    CHECK(d.until([&] { return tray.items().size() == 1 && !tray.items()[0]->id.empty(); }, 6000));
    REQUIRE(tray.items().size() == 1);
    const std::string key = tray.items()[0]->key;
    d.loop.runFor(300);
    CHECK_EQ(tray.item(key)->tooltipTitle, "Qt 도구");
    CHECK(!tray.item(key)->menuPath.empty());
    MenuItem menu;
    bool ok = false;
    tray.fetchMenu(key, [&](bool success, const MenuItem& root) { ok = success; menu = root; });
    CHECK(d.until([&] { return ok; }));
    REQUIRE(menu.children.size() == 4);
    CHECK_EQ(menu.children[0].label, "설정(S)…");
    CHECK(menu.children[1].separator);
    CHECK(menu.children[2].checked);
    CHECK(menu.children[3].submenu);
    tray.menuOpened(key);
    tray.clickMenuItem(key, menu.children[0].id);
    tray.menuClosed(key);
    tray.activate(key, 0, 0);
    CHECK(d.until([&] { return printed.find("clicked settings") != std::string::npos; }));
    CHECK(d.until([&] { return printed.find("activated") != std::string::npos; }));
    d.runner.kill(app);
    CHECK(d.until([&] { return tray.items().empty(); }));
    if (check::failed) std::cerr << printed;
}

// Everything at once in one epoll loop, as in the shell, against live peers
TEST(all_services_idle) {
    Desktop d;
    Agentd daemon;
    d.loop.add(daemon);
    daemon.start();
    ToplevelService toplevels;
    ScreencopyService screencopy;
    DesktopAppsService::Options appOptions;
    appOptions.readOnly = true;
    DesktopAppsService apps(appOptions);
    SniTrayService tray(BusRole::ActiveShell);
    NotificationService notifications(BusRole::ActiveShell);
    MprisService mpris;
    SystemControlService::Options systemOptions;
    systemOptions.stateDir = daemon.tmp.path;
    SystemControlService system(systemOptions);
    AgentService agent(daemon.socket());
    for (Service* s : std::initializer_list<Service*>{&toplevels, &screencopy, &apps, &tray, &notifications, &mpris, &system, &agent})
        CHECK(d.loop.add(*s));
    toplevels.start();
    apps.start();
    tray.start();
    notifications.start();
    mpris.start();
    system.start();
    agent.start();
    d.open("app.a");
    d.runner.run({"python3", OS_SERVICES_TEST_DIR "/fake_apps.py", "tray", "x", daemon.tmp.path + "/log"}, [](const ProcessResult&) {});
    d.runner.run({"python3", OS_SERVICES_TEST_DIR "/fake_apps.py", "player", "x", daemon.tmp.path + "/log"}, [](const ProcessResult&) {});
    d.runner.run({"notify-send", "-t", "300", "안녕"}, [](const ProcessResult&) {});
    CHECK(d.until([&] {
        return toplevels.windows().size() == 1 && tray.items().size() == 1 && mpris.players().size() == 1 && agent.online()
            && !notifications.history().empty() && notifications.toasts().empty();
    }, 6000));
    d.loop.runFor(1500);
    // The system bus is the real one, so a battery report may fall into the measurement
    uint64_t others = 0, best = UINT64_MAX;
    for (int i = 0; i < 3 && best; i++) {
        d.loop.resetCounters();
        d.loop.runFor(2000);
        const auto& by = d.loop.wakeupsByService();
        const auto it = by.find(system.name());
        const uint64_t fromSystem = it == by.end() ? 0 : it->second;
        others += d.loop.wakeups() - fromSystem;
        best = std::min(best, d.loop.wakeups());
        std::cout << "    idle 2 s with 10 services: " << d.loop.wakeups() << " wakeups\n";
    }
    CHECK_EQ(best, 0u);
    CHECK_EQ(others, 0u);
}

int main(int argc, char** argv) { return check::runAll(argc, argv); }
