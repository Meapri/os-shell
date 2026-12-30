// Looks at the real desktop and changes nothing. Prints what it sees; exits with 77 without a session.
#include "check.hpp"

#include "os_services/os_services.hpp"
#include "os_services/paths.hpp"

#include <iomanip>

using namespace os_services;

namespace {

int opaquePixels(const ImagePtr& image) {
    int n = 0;
    for (size_t i = 3; image && i < image->pixels.size(); i += 4) n += image->pixels[i] > 200;
    return n;
}

} // namespace

TEST(desktop) {
    if (envOr("HYPRLAND_INSTANCE_SIGNATURE", "").empty() || envOr("WAYLAND_DISPLAY", "").empty()) {
        std::cout << "skipped: no Hyprland session\n";
        exit(77);
    }
    EventLoop loop;
    HyprlandService hyprland;
    ToplevelService toplevels;
    DesktopAppsService::Options appOptions;
    appOptions.readOnly = true;
    DesktopAppsService apps(appOptions);
    SniTrayService tray(BusRole::ReadOnly);
    NotificationService notifications(BusRole::ReadOnly);
    MprisService mpris;
    SystemControlService system;
    AgentService agent;
    ScreencopyService screencopy;
    for (Service* s : std::initializer_list<Service*>{&hyprland, &toplevels, &apps, &tray, &notifications, &mpris, &system, &agent, &screencopy})
        CHECK(loop.add(*s));
    CHECK(hyprland.start());
    CHECK(toplevels.start());
    apps.start();
    CHECK(tray.start());
    CHECK(notifications.start());
    CHECK(mpris.start());
    system.start();
    agent.start();
    CHECK(loop.runUntil([&] { return hyprland.ready() && toplevels.ready() && agent.online() && system.ime().running
                                  && system.audio().available && system.network().available; }, 5000));
    loop.runFor(800);

    std::cout << "hyprland: workspace " << hyprland.focusedWorkspace() << ", layout " << hyprland.layout() << ", windows per workspace";
    for (const WorkspaceInfo& w : hyprland.userWorkspaces()) std::cout << " " << w.id << ":" << w.windows;
    std::cout << ", agent spaces";
    for (const WorkspaceInfo& w : hyprland.agentSpaces()) std::cout << " " << w.id << ":" << w.windows;
    std::cout << ", parked " << hyprland.bubbleWindows().size() << "\n";
    int mapped = 0;
    for (const HyprWindow& w : hyprland.windows()) {
        const Toplevel* t = toplevels.byAddress(w.address);
        mapped += t != nullptr;
        const DesktopApp* app = apps.forWindowClass(w.appClass);
        std::cout << "  " << w.appClass << " (" << (app ? app->name : "no desktop entry") << ") on " << w.workspaceName
                  << (w.floating ? ", floating" : "") << (hyprland.activeWindow() == &w ? ", active" : "") << "\n";
        CHECK(!w.stableId.empty());
    }
    CHECK(!hyprland.windows().empty());
    CHECK(!hyprland.monitors().empty());
    std::cout << "toplevels: " << toplevels.windows().size() << ", " << mapped << " matched to Hyprland windows\n";
    CHECK_EQ(mapped, int(hyprland.windows().size()));

    std::cout << "apps: " << apps.apps().size() << ", icon theme " << apps.icons().theme() << "\n";
    CHECK(apps.apps().size() > 20);
    int withIcon = 0;
    for (const DesktopApp* app : apps.apps()) {
        if (apps.icon(*app, 48)) withIcon++;
        else std::cout << "  no icon: " << app->id << " (" << app->icon << ")\n";
    }
    std::cout << "  icons found for " << withIcon << " of " << apps.apps().size() << "\n";
    for (const auto& [query, expected] : std::vector<std::pair<const char*, const char*>>{
             {"ㄱㅅㄱ", "org.gnome.Calculator"}, {"ㅍㅇㅍㅅ", "firefox"}, {"dolphin", "org.kde.dolphin"}, {"t3 code", ""}}) {
        const auto hits = apps.search(query, 3);
        REQUIRE(!hits.empty());
        const DesktopApp& app = *hits[0].app;
        if (*expected) CHECK_EQ(app.id, expected);
        const ImagePtr icon = apps.icon(app, 128);
        std::cout << "  \"" << query << "\" -> " << app.name << " [" << app.id << "], icon "
                  << apps.icons().find(app.icon, 128) << ", " << opaquePixels(icon) << " opaque pixels of 16384\n";
        CHECK(icon && icon->width == 128 && icon->height == 128);
        CHECK(opaquePixels(icon) > 2000);
    }

    const auto percent = [](double v) { return int(v * 100 + 0.5); };
    std::cout << "ime: " << system.ime().mode << "\naudio: " << percent(system.audio().volume) << "%"
              << (system.audio().muted ? " muted" : "") << "\nbrightness: " << percent(system.brightness().value) << "%\n";
    CHECK(system.ime().mode == "hangul" || system.ime().mode == "en");
    CHECK(system.brightness().available && system.brightness().value > 0 && system.brightness().value <= 1);
    const BatteryState& b = system.battery();
    CHECK(b.available && b.percent > 0 && b.percent <= 100);
    CHECK(!b.watts || (*b.watts >= 0 && *b.watts < 150));
    std::cout << "battery: " << b.percent << "%, " << (b.charging() ? "charging" : b.onAcPower ? "on AC" : "discharging");
    if (b.watts) std::cout << ", " << std::fixed << std::setprecision(2) << *b.watts << " W" << (b.wattsCorrected ? " (corrected)" : "");
    if (const auto left = b.minutesLeft()) std::cout << ", " << *left << " min";
    std::cout << "\nwi-fi: " << (system.network().wifiEnabled ? "on" : "off")
              << (system.network().ssid.empty() ? ", not connected" : ", connected") << ", signal " << system.network().signal
              << "\nbluetooth: " << (!system.bluetooth().available ? "none" : system.bluetooth().powered ? "on" : "off")
              << "\npower profile: " << system.powerProfile().active << "\ntheme: " << (system.lightMode() ? "light" : "dark")
              << "\nbar: " << system.barPrefs().edge << "\n";
    CHECK(system.bluetooth().available);
    CHECK(!system.powerProfile().active.empty());

    std::cout << "tray:";
    for (const TrayItem* i : tray.items()) std::cout << " " << i->id << (i->menuPath.empty() ? "" : "+menu");
    std::cout << "\nmedia:";
    for (const MediaPlayer* p : mpris.players()) std::cout << " " << p->identity << (p->playing() ? " (playing)" : "");
    CHECK(!tray.isWatcher());
    CHECK(!notifications.isServer());

    bool pong = false;
    agent.ping([&](bool ok, const Json&) { pong = ok; });
    CHECK(loop.runUntil([&] { return pong; }, 2000));
    std::cout << "\nos-agentd: " << agent.status().version << ", engines";
    for (const std::string& e : agent.status().availableEngines) std::cout << " " << e;
    std::cout << ", " << agent.tasks().size() << " tasks, " << agent.runningCount() << " running\n";

    CHECK(!screencopy.connected());
    CHECK_EQ(screencopy.framesRequested(), 0u);

    // Someone is using this desktop, so events may arrive. Each wakeup has to belong to one.
    for (int i = 0; i < 5; i++) {
        uint64_t events = 0;
        const int id = hyprland.event.connect([&](const std::string&, const std::string&) { events++; });
        loop.resetCounters();
        loop.runFor(2000);
        hyprland.event.disconnect(id);
        std::cout << "idle 2 s: " << loop.wakeups() << " wakeups";
        for (const auto& [service, count] : loop.wakeupsByService()) if (count) std::cout << " " << service << "=" << count;
        std::cout << " (" << events << " Hyprland events)\n";
        if (loop.wakeups() == 0) break;
    }
}

int main(int argc, char** argv) { return check::runAll(argc, argv); }
