#include "SettingsView.h"
#include "SingleInstance.h"
#include "UiUiLinux/IprVulkanSurfaceBackend.h"
#include "UiUiLinux/UiUiLinuxHost.h"
#include <malloc.h>
#include <sys/epoll.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <chrono>
#include <cstdio>
#include <future>
#include <string_view>

using namespace uiui;

namespace {
constexpr const char *kAppId = "os-settings";

long long nowUs() {
    using namespace std::chrono;
    return duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
}

// --stats: what tests/e2e.sh measures and clicks by.
class Console {
    public:
    Console(wayland::WaylandApp &app, LinuxHost &host, SettingsView &view, Model &model)
        : app_(app), host_(host), view_(view), model_(model), firstFrame_(app.loop(), [this] { reportFirstFrame(); }),
          input_(app.loop().watch(STDIN_FILENO, EPOLLIN, [this](uint32_t) { read(); })) {
        std::printf("ready %lld\n", nowUs());
        firstFrame_.start(std::chrono::microseconds(500), std::chrono::microseconds(500));
    }

    private:
    void reportFirstFrame() {
        if (host_.surface().stats().presents > 0) {
            std::printf("presented %lld\n", nowUs());
            firstFrame_.stop();
        }
    }

    void read() {
        char buffer[256];
        const ssize_t size = ::read(STDIN_FILENO, buffer, sizeof(buffer));
        const std::string_view command(buffer, size > 0 ? size_t(size) : 0);
        if (command.starts_with("stats")) {
            const auto &stats = host_.surface().stats();
            std::printf("stats updates=%llu presents=%llu wakeups=%llu\n", static_cast<unsigned long long>(stats.updates),
                        static_cast<unsigned long long>(stats.presents),
                        static_cast<unsigned long long>(app_.loop().stats().wakeups));
        } else if (command.starts_with("state")) {
            const auto size = host_.surface().size();
            std::printf("state section=%s dark=%d size=%dx%d\n", infoOf(view_.section()).id, model_.dark(), size.width, size.height);
        } else if (command.starts_with("controls")) {
            for (const auto &[name, point] : view_.targets()) std::printf("control|%s|%.0f|%.0f\n", name.c_str(), point.x, point.y);
        } else {
            app_.quit();
        }
    }

    wayland::WaylandApp &app_;
    LinuxHost &host_;
    SettingsView &view_;
    Model &model_;
    wayland::Timer firstFrame_;
    std::unique_ptr<wayland::EventLoop::Watch> input_;
};

// A Wayland client cannot raise itself; the compositor does it.
void bringToFront(Model &model) {
    for (const auto &window : model.hyprland.windows()) {
        if (window.pid == getpid()) {
            model.hyprland.focusWindow(window.address);
            return;
        }
    }
}
} // namespace

int main(int argc, char **argv) {
    // Keep glibc to one malloc arena so short-lived init/Vulkan threads do not leave permanent multi-MB arenas.
    mallopt(M_ARENA_MAX, 1);
    std::string error;
    const auto options = Options::parse(argc, argv, error);
    if (!options) {
        std::fprintf(stderr, "os-settings: %s\n%s", error.c_str(), kUsage);
        return 2;
    }
    if (options->help) {
        std::fputs(kUsage, stdout);
        return 0;
    }
    if (options->stats) {
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        std::printf("started %lld\n", nowUs());
    }
    using Kind = InstanceCommand::Kind;
    SingleInstance instance;
    switch (instance.acquire({options->toggle ? Kind::Quit : Kind::Show, options->toggle ? std::nullopt : options->section})) {
        case SingleInstance::Result::Delivered: return 0;
        case SingleInstance::Result::Failed:
            std::fprintf(stderr, "os-settings: %s: no answer, or it cannot be used\n", instance.path().c_str());
            return 1;
        case SingleInstance::Result::Primary: break;
    }

    // Create the Vulkan device concurrently with Wayland connection, Fontconfig init, and initial page setup.
    auto deviceFuture = std::async(std::launch::async, [] { return wayland::IprVulkanSurfaceBackend::createDevice(); });

    const auto app = wayland::WaylandApp::connect(&error);
    if (!app) {
        std::fprintf(stderr, "os-settings: %s\n", error.c_str());
        return 1;
    }
    const Section initialSection = options->section.value_or(Section::Appearance);
    // Only lightweight local state before the first frame; background services start right after first present.
    Model model(app->loop());
    model.prepareInitial(initialSection, options->dark, app->outputs());

    // Declared before view/host so Vulkan device outlives them on exit.
    std::shared_ptr<ipr::vulkan::Device> device;
    std::unique_ptr<LinuxHost> host;
    auto view = SettingsView::create(
        model, initialSection,
        {.close = [&] { app->quit(); }, .move = [&host] { host->surface().startMove(); }}
    );
    // Warm up text layout & glyph shaping for the initial window size while Vulkan device finishes initializing.
    view->setFrame({0, 0, 920, 620});
    view->layoutIfNeeded();

    device = deviceFuture.get();
    if (!device) {
        std::fprintf(stderr, "os-settings: no Vulkan device can present to Wayland\n");
        return 1;
    }

    const auto applyAppearance = [&] {
        host->setAppearance(model.dark() ? UserInterfaceStyle::Dark : UserInterfaceStyle::Light);
    };
    host = LinuxHost::createWindow(
        *app,
        {.title = "설정", .appId = kAppId, .size = {920, 620}, .minimumSize = {760, 520}, .maximumSize = {}, .opaque = true},
        std::make_unique<wayland::IprVulkanSurfaceBackend>(device),
        [&] {
            auto controller = std::make_shared<ViewController>();
            controller->setView(view);
            return controller;
        }
    );
    applyAppearance();
    model.changed = [&] {
        applyAppearance();
        view->refresh();
    };
    host->setCloseHandler([&] { app->quit(); });
    host->setKeyHandler([&](const wayland::KeyInput &key) {
        const bool control = key.modifiers & wayland::ModifierControl;
        const double page = view->bounds().size.height * 0.7;
        switch (key.keysym) {
            case XKB_KEY_Escape:
                if (key.pressed) app->quit();
                return true;
            case XKB_KEY_w:
            case XKB_KEY_q:
                if (key.pressed && control) app->quit();
                return control;
            case XKB_KEY_Up:
            case XKB_KEY_ISO_Left_Tab:
                if (key.pressed) view->show(sectionAfter(view->section(), -1));
                return true;
            case XKB_KEY_Down:
            case XKB_KEY_Tab:
                if (key.pressed) view->show(sectionAfter(view->section(), 1));
                return true;
            case XKB_KEY_Page_Up:
            case XKB_KEY_Page_Down:
                if (key.pressed) view->scrollBy(key.keysym == XKB_KEY_Page_Up ? -page : page);
                return true;
            default: return false;
        }
    });
    instance.onCommand = [&](const InstanceCommand &command) {
        if (command.kind == Kind::Quit) {
            app->quit();
            return;
        }
        model.startDeferred();
        if (command.section) view->show(*command.section);
        bringToFront(model);
    };
    const auto commands = app->loop().watch(instance.fd(), EPOLLIN, [&](uint32_t) { instance.dispatch(); });
    host->show();

    // Start live services right after the first frame is presented, keeping launch contention and wakeups minimal.
    wayland::Timer startServices(app->loop(), [&] {
        if (host->surface().stats().presents > 0) {
            startServices.stop();
            model.startDeferred();
            malloc_trim(0);
        }
    });
    startServices.start(std::chrono::milliseconds(30), std::chrono::milliseconds(10));

    std::unique_ptr<Console> console;
    if (options->stats) {
        console = std::make_unique<Console>(*app, *host, *view, model);
    }
    const int code = app->run();
    startServices.stop();
    model.changed = {};
    console.reset();
    view.reset();
    host.reset();
    if (!app->connectionError().empty()) {
        std::fprintf(stderr, "os-settings: %s\n", app->connectionError().c_str());
    }
    return code;
}
