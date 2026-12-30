// The bar's panels on the real services, driven by lines on stdin. For a private compositor only.
#include "os_shell/bar/overview_panel.hpp"
#include "os_shell/bar/spatial_ring_panel.hpp"
#include "os_shell/bar/taskbar_panel.hpp"

#include <sys/epoll.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <string_view>

using namespace os_shell;
using namespace os_shell::bar;

namespace {
const char *nameOf(uiui::wayland::LumenGlassClient::State state) {
    using State = uiui::wayland::LumenGlassClient::State;
    switch (state) {
        case State::Unavailable: return "unavailable";
        case State::Idle: return "idle";
        case State::Preparing: return "preparing";
        case State::Active: return "active";
        case State::Fallback: return "fallback";
    }
    return "?";
}

void describe(const char *name, uiui::LinuxHost &host) {
    const auto &surface = host.surface();
    std::cout << "  " << name << " shown=" << surface.isShown() << " mapped=" << surface.isMapped()
              << " presents=" << surface.stats().presents << " updates=" << surface.stats().updates
              << " glass=" << nameOf(surface.glass().state()) << " error=" << surface.glass().lastError() << "\n";
}
} // namespace

int main() {
    std::string error;
    auto app = uiui::wayland::WaylandApp::connect(&error);
    if (!app) {
        std::cerr << error << "\n";
        return 1;
    }
    auto &loop = app->loop();

    os_services::HyprlandService hypr;
    os_services::DesktopAppsService apps;
    os_services::SniTrayService tray(os_services::BusRole::ActiveShell);
    os_services::SystemControlService::Options options;
    options.systemBus = false;
    if (const char *sysfs = getenv("TEST_SYSFS")) {
        options.sysfs = sysfs;
    }
    if (const char *bin = getenv("TEST_BIN")) {
        options.binDir = bin;
    }
    os_services::SystemControlService system(options);
    os_services::AgentService agent;
    os_services::ScreencopyService screencopy;
    apps.ruleLauncher = [&](const auto &entry, const auto &argv, auto mode) { return hypr.launch(entry, argv, mode); };

    std::vector<std::unique_ptr<uiui::wayland::EventLoop::Watch>> watches;
    for (os_services::Service *service : std::initializer_list<os_services::Service *>{&hypr, &apps, &tray, &system, &agent, &screencopy}) {
        watches.push_back(loop.watch(service->fd(), EPOLLIN, [service](uint32_t) { service->dispatch(); }));
    }
    hypr.start();
    apps.start();
    tray.start();
    system.start();
    agent.start();

    const auto say = [](const std::string &line) { std::cout << "ACTION " << line << std::endl; };
    ShellContext context{*app, uiui::wayland::IprVulkanSurfaceBackend::createDevice(), {}, {}};
    context.services = {.hypr = &hypr, .apps = &apps, .tray = &tray, .system = &system, .agent = &agent, .screencopy = &screencopy};
    static const std::string_view panels[] = {"StartMenu", "Launcher", "ControlCenter", "QuickAgent", "AgentHub", "SessionMenu", "Overview", "SpatialRing"};
    context.actions.togglePanel = [&](PanelId panel) { say("togglePanel " + std::string(panels[int(panel)])); };
    context.actions.openQuickAgent = [&](const std::string &prompt) { say("openQuickAgent [" + prompt + "]"); };
    context.actions.openAgentHub = [&](const std::string &task) { say("openAgentHub [" + task + "]"); };

    auto taskbar = std::make_unique<TaskbarPanel>(context);
    auto ring = std::make_unique<SpatialRingPanel>(context);
    auto overview = std::make_unique<OverviewPanel>(context);
    ring->onOpenChanged = [&](bool open) { taskbar->setPanelOpen(PanelId::SpatialRing, open); say(open ? "ring open" : "ring closed"); };
    overview->onOpenChanged = [&](bool open) { taskbar->setPanelOpen(PanelId::Overview, open); say(open ? "overview open" : "overview closed"); };
    context.actions.openOverview = [&](bool all) { say("openOverview"); overview->open(all); };
    hypr.actionFailed.connect([&](const std::string &why) { say("hypr failed " + why); });

    std::string buffer;
    std::unique_ptr<uiui::wayland::Timer> idle;
    const auto command = [&](const std::string &line) {
        std::istringstream in(line);
        std::string verb, word;
        in >> verb;
        if (verb == "stats") {
            std::cout << "stats wakeups=" << loop.stats().wakeups << " visible=" << taskbar->isVisible()
                      << " menu=" << taskbar->isMenuOpen() << " ring=" << ring->isOpen() << " overview=" << overview->isOpen()
                      << " cards=" << overview->cardCount() << " selected=" << overview->selectedWindow() << "\n";
            describe("bar", taskbar->barHost());
            describe("sensor", taskbar->sensorHost());
            describe("menu", taskbar->menuHost());
            describe("ring", ring->host());
            describe("overview", overview->host());
            const auto frame = taskbar->barFrame();
            std::cout << "  frame " << frame.x << " " << frame.y << " " << frame.width << " " << frame.height << std::endl;
        } else if (verb == "idle") {
            // What happens without anybody touching anything. The timer that ends it is not counted.
            double seconds = 3;
            in >> seconds;
            const auto presents = [&] {
                uint64_t sum = 0;
                for (auto *host : {&taskbar->barHost(), &taskbar->sensorHost(), &taskbar->menuHost(), &ring->host(), &overview->host()}) {
                    sum += host->surface().stats().presents + host->surface().stats().updates;
                }
                return sum;
            };
            loop.post([&, seconds, presents] {
                const auto wakeups = loop.stats().wakeups, frames = presents();
                idle = std::make_unique<uiui::wayland::Timer>(loop, [&, wakeups, frames, presents, seconds] {
                    std::cout << "idle " << seconds << "s frames=" << presents() - frames
                              << " wakeups=" << loop.stats().wakeups - wakeups - 1 << std::endl;
                });
                idle->start(std::chrono::milliseconds(int(seconds * 1000)));
            });
        } else if (verb == "bar") {
            auto prefs = system.barPrefs();
            in >> prefs.edge >> word;
            prefs.autoHide = word == "hide";
            system.setBarPrefs(prefs);
        } else if (verb == "panel") {
            // As if another panel had opened or closed: panel QuickAgent on
            std::string name;
            in >> name >> word;
            const auto found = std::ranges::find(panels, name);
            if (found != std::end(panels)) {
                taskbar->setPanelOpen(PanelId(found - std::begin(panels)), word == "on");
            }
        } else if (verb == "unlock") {
            in >> word;
            word == "prepare" ? taskbar->prepareUnlockReveal() : taskbar->playUnlockReveal();
        } else if (verb == "adaptive") {
            // Off: the theme's own style stays, whatever is behind the glass
            in >> word;
            for (auto *host : {&taskbar->barHost(), &taskbar->menuHost(), &ring->host(), &overview->host()}) {
                host->setAdaptiveAppearance(word == "on");
            }
        } else if (verb == "tray") {
            for (const auto *item : tray.items()) {
                std::cout << "item " << item->key << " " << item->title << std::endl;
            }
        } else if (verb == "menu") {
            size_t index = 0;
            in >> index;
            if (index < tray.items().size()) {
                taskbar->openTrayMenu(tray.items()[index]->key);
            }
        } else if (verb == "ring") {
            int x = 0, y = 0;
            in >> x >> y;
            ring->openAt(x, y);
        } else if (verb == "overview") {
            in >> word;
            overview->open(word != "current");
        } else if (verb == "windows") {
            const auto *active = hypr.activeWindow();
            std::cout << "active " << (active ? active->address : "none") << std::endl;
            for (const auto &window : hypr.windows()) {
                const auto card = overview->cardFrame(window.address);
                std::cout << "window " << window.appClass << " " << window.address << " ws=" << window.workspaceId
                          << " focus=" << window.focusHistoryId << " card=" << (card ? card->x : -1) << "," << (card ? card->y : -1)
                          << "," << (card ? card->width : 0) << "," << (card ? card->height : 0) << std::endl;
            }
        } else if (verb == "visible") {
            in >> word;
            taskbar->setVisible(word == "on");
        } else if (verb == "rebuild") {
            taskbar.reset();
            taskbar = std::make_unique<TaskbarPanel>(context);
        } else if (verb == "quit") {
            app->quit();
        }
    };
    auto input = loop.watch(STDIN_FILENO, EPOLLIN, [&](uint32_t) {
        char chunk[512];
        const auto got = read(STDIN_FILENO, chunk, sizeof(chunk));
        if (got <= 0) {
            app->quit();
            return;
        }
        buffer.append(chunk, size_t(got));
        for (size_t end; (end = buffer.find('\n')) != std::string::npos; buffer.erase(0, end + 1)) {
            command(buffer.substr(0, end));
        }
    });
    std::cout << "ready" << std::endl;
    const int code = app->run();
    if (!app->connectionError().empty()) {
        std::cout << "connection: " << app->connectionError() << std::endl;
    }
    idle.reset();
    overview->shutdown();
    ring->shutdown();
    taskbar->shutdown();
    return code;
}
