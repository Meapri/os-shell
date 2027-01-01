// core_harness   the five panels with real services and the control socket, driven by lines on stdin:
//
//   stats                        one line per surface, loop wakeups and GPU memory
//   osd SYMBOL LABEL VALUE MUTED | osd-hold SECONDS
//   snap ZONE | corner left|right | reserve LEFT TOP RIGHT BOTTOM | poll SECONDS
//   light | dark | panels on|off | quit
//
// $FAKES is a directory with the state, sysfs and tools that stand in for the machine's.
#include "os_shell/core/edge_bubbles_panel.hpp"
#include "os_shell/core/ipc_server.hpp"
#include "os_shell/core/osd_panel.hpp"
#include "os_shell/core/shell_commands.hpp"
#include "os_shell/core/snap_preview_panel.hpp"
#include "os_shell/core/wallpaper_panel.hpp"
#include "os_shell/core/window_corner_controls.hpp"

#include "Vulkan/RenderOutput.h"

#include <sys/epoll.h>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

using namespace os_shell;
using namespace os_shell::core;

namespace {

// Resident GPU memory in KiB, each DRM client once
long gpuMemory() {
    std::map<std::string, long> clients;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/fdinfo")) {
        std::ifstream file(entry.path());
        std::string line, client;
        long sum = 0;
        while (std::getline(file, line)) {
            std::istringstream words(line);
            std::string key, value;
            words >> key >> value;
            if (key == "drm-client-id:") client = value;
            if (key.starts_with("drm-resident-")) sum += std::atol(value.c_str());
        }
        if (!client.empty()) clients[client] = sum;
    }
    long total = 0;
    for (const auto &[client, sum] : clients) total += sum;
    return total;
}

void report(const char *name, uiui::LinuxHost *host) {
    if (!host) {
        std::printf("%s shown=0 mapped=0 glass=unavailable tone=light presents=0 updates=0 images=0 size=0x0 scale=1.00 \n", name);
        return;
    }
    constexpr const char *kGlass[] = {"unavailable", "idle", "preparing", "active", "fallback"};
    auto &surface = host->surface();
    const auto &stats = surface.stats();
    std::printf(
        "%s shown=%d mapped=%d glass=%s tone=%s presents=%llu updates=%llu images=%zu size=%dx%d scale=%.2f %s\n", name,
        host->isShown(), surface.isMapped(), kGlass[int(surface.glass().state())],
        host->effectiveAppearance() == uiui::UserInterfaceStyle::Dark ? "dark" : "light", (unsigned long long)stats.presents,
        (unsigned long long)stats.updates,
        dynamic_cast<uiui::wayland::IprVulkanSurfaceBackend &>(surface.output()).windowOutput().swapchainImageCount(),
        surface.size().width, surface.size().height, surface.scale(), surface.glass().lastError().c_str()
    );
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string error;
    const auto app = uiui::wayland::WaylandApp::connect(&error);
    const auto device = uiui::wayland::IprVulkanSurfaceBackend::createDevice();
    if (!app || !device) {
        std::printf("no %s: %s\n", app ? "Vulkan device" : "connection", error.c_str());
        return 1;
    }

    const char *directory = getenv("FAKES");
    const std::string fakes = directory ? directory : "";
    os_services::SystemControlService::Options options;
    if (!fakes.empty()) {
        options = {.sysfs = fakes + "/sys", .binDir = fakes + "/bin", .stateDir = fakes + "/state", .runtimeDir = fakes,
                   .systemBus = false, .watchIme = false, .watchAudio = true};
    }
    os_services::HyprlandService hypr;
    os_services::DesktopAppsService apps;
    os_services::SystemControlService system(options);
    os_services::MprisService mpris;
    ShellContext context{*app, device, {}, {}};
    context.services.hypr = &hypr;
    context.services.apps = &apps;
    context.services.system = &system;
    context.services.mpris = &mpris;

    std::vector<std::unique_ptr<uiui::wayland::EventLoop::Watch>> watches;
    for (os_services::Service *service : std::initializer_list<os_services::Service *>{&hypr, &apps, &system, &mpris}) {
        watches.push_back(app->loop().watch(service->fd(), EPOLLIN, [service](uint32_t) { service->dispatch(); }));
    }
    hypr.start();
    apps.start();
    system.start();
    mpris.start();

    WallpaperPanel wallpaper(context);
    OsdPanel osd(context);
    EdgeBubblesPanel bubbles(context);
    WindowCornerControlsPanel controls(context);
    SnapPreviewPanel snap(context);
    const std::initializer_list<PanelInterface *> panels{&wallpaper, &osd, &bubbles, &controls, &snap};
    app->setOutputsChangedHandler([&] { wallpaper.syncOutputs(); });

    context.actions.showOsd = [&](const auto &...values) { osd.showOsd(values...); };
    context.actions.setSnapPreview = [&](const std::string &zone) { snap.setZone(zone); };
    context.actions.togglePanel = [](PanelId id) { std::printf("panel %d\n", int(id)); };
    context.actions.closeAllPopups = [] { std::printf("close all\n"); };
    context.actions.openSettings = [] { std::printf("settings\n"); };
    context.actions.openStartMenu = [](bool all) { std::printf("start menu all=%d\n", all); };
    context.actions.openOverview = [](bool all) { std::printf("overview all=%d\n", all); };
    context.actions.openSpatialRing = [](int x, int y) { std::printf("ring %d %d\n", x, y); };
    const auto setLight = [&](bool light) {
        for (auto *panel : panels) panel->setAppearance(light);
    };
    system.themeChanged.connect([&] { setLight(system.lightMode()); });
    hypr.actionFailed.connect([](const std::string &reason) { std::printf("action failed: %s\n", reason.c_str()); });

    ShellCommands commands(context.services, context.actions, {.quit = [&] { app->quit(); }});
    IpcServer ipc(app->loop(), [&](const auto &words) { return commands.run(words); });
    if (!ipc.start({}, &error)) std::printf("ipc: %s\n", error.c_str());

    os_services::Insets reserved;
    const auto run = [&](const std::string &line) {
        std::istringstream words(line);
        std::string verb;
        words >> verb;
        if (verb == "stats") {
            report("wallpaper", wallpaper.host());
            report("osd", osd.host());
            report("bubbles", bubbles.host());
            report("tooltip", bubbles.tooltipHost());
            report("controls", controls.host());
            report("snap", snap.host());
            std::string slots;
            for (const auto &slot : bubbles.slots()) slots += " " + slot;
            std::printf("slots%s\n", slots.c_str());
            const auto &loop = app->loop().stats();
            std::printf(
                "state expanded=%d popover=%d wakeups=%llu gpu=%ld\n", controls.isExpanded(), controls.isPopoverOpen(),
                (unsigned long long)loop.wakeups, gpuMemory()
            );
        } else if (verb == "osd") {
            std::string symbol, label;
            double value = 0;
            bool muted = false;
            words >> symbol >> label >> value >> muted;
            osd.showOsd(symbol, label, value, muted);
        } else if (verb == "osd-hold") {
            double seconds = 0;
            words >> seconds;
            osd.setDuration(seconds);
        } else if (verb == "snap") { // snaps the active window, and prints where the preview would have been
            using os_services::SnapZone;
            static const std::map<std::string, SnapZone> kZones = {
                {"left", SnapZone::Left}, {"right", SnapZone::Right}, {"top-left", SnapZone::TopLeft},
                {"top-right", SnapZone::TopRight}, {"bottom-left", SnapZone::BottomLeft},
                {"bottom-right", SnapZone::BottomRight}, {"center", SnapZone::Center}, {"maximize", SnapZone::Maximize}};
            std::string zone;
            words >> zone;
            const auto *monitor = focusedMonitor(&hypr);
            if (!monitor || !kZones.contains(zone)) return;
            const auto screen = logicalRect(*monitor);
            const auto rect = *snapZoneRect(zone, {screen.width, screen.height}, reserved);
            std::printf("preview at=%g,%g,%g,%g\n", rect.x, rect.y, rect.width, rect.height);
            if (const auto *window = hypr.activeWindow()) hypr.snapWindow(kZones.at(zone), window->address);
        } else if (verb == "poll") {
            double seconds = 0;
            words >> seconds;
            controls.setGeometryPolling(seconds);
        } else if (verb == "corner") {
            auto prefs = system.barPrefs();
            words >> prefs.windowControlsCorner;
            system.setBarPrefs(prefs);
        } else if (verb == "edge") {
            auto prefs = system.barPrefs();
            words >> prefs.edge;
            system.setBarPrefs(prefs);
        } else if (verb == "reserve") {
            auto &insets = reserved = {};
            words >> insets.left >> insets.top >> insets.right >> insets.bottom;
            hypr.setReserved(insets);
            snap.setReserved(insets);
            controls.setReserved(insets);
        } else if (verb == "light" || verb == "dark") {
            setLight(verb == "light");
        } else if (verb == "panels") {
            std::string state;
            words >> state;
            for (auto *panel : {static_cast<PanelInterface *>(&bubbles), static_cast<PanelInterface *>(&controls)}) {
                panel->setVisible(state == "on");
            }
        } else if (verb == "quit") {
            app->quit();
        } else {
            std::printf("unknown command %s\n", line.c_str());
        }
    };
    std::string input;
    const auto commandWatch = app->loop().watch(STDIN_FILENO, EPOLLIN, [&](uint32_t) {
        char buffer[512];
        const ssize_t size = read(STDIN_FILENO, buffer, sizeof(buffer));
        if (size <= 0) return app->quit();
        input.append(buffer, size_t(size));
        for (size_t end; (end = input.find('\n')) != std::string::npos; input.erase(0, end + 1)) run(input.substr(0, end));
    });
    const int code = app->run();
    ipc.stop();
    for (auto *panel : panels) panel->shutdown();
    std::printf("exit %d %s\n", code, app->connectionError().c_str());
    return code;
}
