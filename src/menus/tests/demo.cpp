// os-shell-menus-demo [--wallpaper IMAGE]   the menus in the test sandbox, driven from standard input:
//
//   open|close|toggle start|all|launcher|control|session    stats PANEL    field start|launcher
//   light | dark    toasts off|on    inset POINTS    state    quit
//
// It owns the notification bus name and takes the keyboard, so it refuses to run outside tests/e2e/sandbox.sh.
#include "os_shell/menus/menus.hpp"

#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUiLinux/LinuxTextField.h"
#include "UiUi/Views/Slider/Slider.h"

#include <sys/epoll.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>
#include <string_view>

using namespace os_shell;
namespace wl = uiui::wayland;

namespace {

template <typename V> std::shared_ptr<V> find(const std::shared_ptr<uiui::View> &view, bool visible = false) {
    if (visible && view->isHidden()) return nullptr;
    if (auto match = std::dynamic_pointer_cast<V>(view)) return match;
    for (const auto &child : view->allSubviews())
        if (auto match = find<V>(child, visible)) return match;
    return nullptr;
}

struct Demo {
    std::unique_ptr<wl::WaylandApp> app = wl::WaylandApp::connect();
    std::shared_ptr<ipr::vulkan::Device> device = wl::IprVulkanSurfaceBackend::createDevice();

    os_services::HyprlandService hypr;
    os_services::DesktopAppsService apps;
    os_services::NotificationService notifications{os_services::BusRole::ActiveShell};
    os_services::MprisService mpris;
    os_services::SystemControlService system{options()};
    os_services::AgentService agent;
    std::vector<std::unique_ptr<wl::EventLoop::Watch>> watches;

    std::unique_ptr<ShellContext> context;
    std::unique_ptr<uiui::LinuxHost> wallpaper;
    std::unique_ptr<StartMenuPanel> start;
    std::unique_ptr<LauncherPanel> launcher;
    std::unique_ptr<ControlCenterPanel> control;
    std::unique_ptr<NotificationsPanel> toasts;
    std::unique_ptr<SessionMenuPanel> session;
    std::string input;

    static os_services::SystemControlService::Options options() {
        os_services::SystemControlService::Options options;
        if (const char *sysfs = std::getenv("DEMO_SYSFS")) options.sysfs = sysfs;
        options.watchIme = false;
        return options;
    }

    void serve(os_services::Service &service) {
        watches.push_back(app->loop().watch(service.fd(), EPOLLIN, [&service](uint32_t) { service.dispatch(); }));
    }

    void run(const char *image) {
        for (os_services::Service *service : std::initializer_list<os_services::Service *>{
                 &hypr, &apps, &notifications, &mpris, &system, &agent})
            serve(*service);
        hypr.start();
        apps.start();
        notifications.start();
        mpris.start();
        system.start();
        agent.start();
        apps.ruleLauncher = [](const os_services::DesktopApp &launched, const auto &, os_services::LaunchMode) {
            std::printf("launch floating %s\n", launched.id.c_str());
            return true;
        };
        context = std::make_unique<ShellContext>(ShellContext{*app, device, {}, {}});
        context->services = {.hypr = &hypr, .toplevel = nullptr, .apps = &apps, .tray = nullptr,
                             .notifications = &notifications, .mpris = &mpris, .system = &system, .agent = &agent,
                             .screencopy = nullptr};
        context->actions.togglePanel = [this](PanelId id) {
            std::printf("action togglePanel %d\n", int(id));
            if (id == PanelId::SessionMenu) session->toggle();
        };
        context->actions.openSettings = [] { std::printf("action openSettings\n"); };
        context->actions.openQuickAgent = [](const std::string &text) { std::printf("action openQuickAgent [%s]\n", text.c_str()); };
        context->actions.openAgentHub = [](const std::string &task) { std::printf("action openAgentHub [%s]\n", task.c_str()); };
        if (image) showWallpaper(image);
        start = std::make_unique<StartMenuPanel>(*context);
        launcher = std::make_unique<LauncherPanel>(*context);
        control = std::make_unique<ControlCenterPanel>(*context);
        toasts = std::make_unique<NotificationsPanel>(*context);
        session = std::make_unique<SessionMenuPanel>(*context);
        watches.push_back(app->loop().watch(STDIN_FILENO, EPOLLIN, [this](uint32_t) { read(); }));
        std::printf("ready\n");
        const int code = app->run();
        watches.clear();
        for (PanelInterface *panel : std::initializer_list<PanelInterface *>{
                 start.get(), launcher.get(), control.get(), toasts.get(), session.get()})
            panel->shutdown();
        std::printf("exit %d %s\n", code, app->connectionError().c_str());
    }

    void showWallpaper(const char *path) {
        wallpaper = uiui::LinuxHost::createPanel(
            *app,
            {.nameSpace = "demo-wallpaper", .output = {}, .layer = wl::Layer::Background,
             .anchors = wl::AnchorTop | wl::AnchorBottom | wl::AnchorLeft | wl::AnchorRight, .size = {},
             .exclusiveZone = -1, .margins = {}, .keyboard = wl::KeyboardInteractivity::None},
            context->makeBackend(), [path] {
                auto view = std::make_shared<uiui::ImageView>(uiui::Image::fromFile(path));
                view->setContentGravity(ipr::ContentGravity::ResizeAspectFill);
                auto controller = std::make_shared<uiui::ViewController>();
                controller->setView(view);
                return controller;
            }
        );
        wallpaper->show();
    }

    uiui::LinuxHost *hostOf(const std::string &name) const {
        return name == "launcher"  ? launcher->host()
               : name == "control" ? control->host()
               : name == "session" ? session->host()
               : name == "toasts"  ? toasts->host()
                                   : start->host();
    }

    void command(const std::string &line) {
        std::istringstream words(line);
        std::string verb, name;
        words >> verb >> name;
        PanelInterface *panel = name == "launcher"  ? static_cast<PanelInterface *>(launcher.get())
                                : name == "control" ? static_cast<PanelInterface *>(control.get())
                                : name == "session" ? static_cast<PanelInterface *>(session.get())
                                                    : static_cast<PanelInterface *>(start.get());
        if (verb == "open" && name == "all") {
            start->open(true);
        } else if (verb == "open" || verb == "close") {
            panel->setVisible(verb == "open");
        } else if (verb == "toggle") {
            panel->setVisible(!panel->isVisible());
        } else if (verb == "stats") {
            constexpr const char *glass[] = {"unavailable", "idle", "preparing", "active", "fallback"};
            if (auto *host = hostOf(name)) {
                auto &surface = host->surface();
                auto &backend = static_cast<wl::IprVulkanSurfaceBackend &>(surface.output());
                std::printf("stats shown=%d mapped=%d glass=%s updates=%llu presents=%llu wakeups=%llu images=%zu\n",
                            surface.isShown(), surface.isMapped(), glass[int(surface.glass().state())],
                            static_cast<unsigned long long>(surface.stats().updates),
                            static_cast<unsigned long long>(surface.stats().presents),
                            static_cast<unsigned long long>(app->loop().stats().wakeups),
                            size_t(backend.isAttached()));
            } else {
                std::printf("stats shown=0 mapped=0 glass=idle updates=0 presents=0 wakeups=%llu images=0\n",
                            static_cast<unsigned long long>(app->loop().stats().wakeups));
            }
        } else if (verb == "field") {
            const auto *host = hostOf(name);
            const auto field = host ? find<uiui::LinuxTextField>(host->contentWindow()) : nullptr;
            if (field) {
                std::printf("field text=[%s] preedit=[%s] active=%d blinks=%d\n", field->text().c_str(),
                            field->preedit().c_str(), field->isActive(), field->isCaretBlinking());
            } else {
                std::printf("field text=[] preedit=[] active=0 blinks=0\n");
            }
        } else if (verb == "light" || verb == "dark") {
            system.setLightMode(verb == "light");
        } else if (verb == "toasts") {
            toasts->setVisible(name == "on");
        } else if (verb == "inset") {
            toasts->setRightInset(std::atoi(name.c_str()));
        } else if (verb == "state") {
            const auto *player = mpris.active();
            std::printf("state volume=%.2f muted=%d brightness=%.2f wifi=%d ssid=[%s] bluetooth=%d dnd=%d light=%d "
                        "profile=%s battery=%d toasts=%zu history=%zu playing=%d track=[%s]\n",
                        system.audio().volume, system.audio().muted, system.brightness().value,
                        system.network().wifiEnabled, system.network().ssid.c_str(), system.bluetooth().powered,
                        notifications.dnd(), system.lightMode(), system.powerProfile().active.c_str(),
                        system.battery().percent, notifications.toasts().size(), notifications.history().size(),
                        player && player->playing(), player ? player->title.c_str() : "");
        } else {
            app->quit();
        }
    }

    void read() {
        char buffer[512];
        const ssize_t size = ::read(STDIN_FILENO, buffer, sizeof buffer);
        if (size <= 0) {
            app->quit();
            return;
        }
        input.append(buffer, size_t(size));
        for (size_t end; (end = input.find('\n')) != std::string::npos; input.erase(0, end + 1)) command(input.substr(0, end));
    }
};

} // namespace

int main(int argc, char **argv) {
    if (!std::getenv("OS_SHELL_MENUS_SANDBOX")) {
        std::fprintf(stderr, "os-shell-menus-demo: only for tests/e2e/sandbox.sh\n");
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    Demo demo;
    if (!demo.app || !demo.device) {
        std::printf("no compositor or Vulkan device\n");
        return 1;
    }
    demo.run(argc > 2 && std::strcmp(argv[1], "--wallpaper") == 0 ? argv[2] : nullptr);
    return 0;
}
