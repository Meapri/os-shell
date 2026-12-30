// os-lock-preview   the lock screen in a plain window: nothing is locked, and closing it is enough to leave.
#include "lock_screen_controller.hpp"
#include "stats_console.hpp"

#include "UiUiLinux/IprVulkanSurfaceBackend.h"
#include "UiUiLinux/UiUiLinuxHost.h"
#include "UiUiLinux/WaylandApp.h"

#include <sys/epoll.h>
#include <unistd.h>

#include <clocale>
#include <cstdio>
#include <string>
#include <string_view>

using namespace uiui;
using namespace os_lock;

namespace {

constexpr const char *kUsage =
    "usage: os-lock-preview [--password TEXT] [--delay MS] [--failures N] [--pam] [--stats]\n"
    "  --password   the one that unlocks (default: lumen)\n"
    "  --delay      how long checking it takes\n"
    "  --failures   deny this many attempts first\n"
    "  --pam        check the real password instead. pam_faillock counts failures here, too.\n"
    "  --stats      report events, and answer stats, state, controls and quit on stdin; not with --pam\n"
    "Power buttons only print what they would do.\n";

struct Arguments {
    MockAuthBackend::Options mock;
    bool pam = false, stats = false;
};

bool parse(int argc, char **argv, Arguments &out) {
    for (int index = 1; index < argc; ++index) {
        const std::string_view name = argv[index];
        const char *value = index + 1 < argc ? argv[index + 1] : nullptr;
        if (name == "--pam") out.pam = true;
        else if (name == "--stats") out.stats = true;
        else if (!value) return false;
        else if (name == "--password") out.mock.password = value, ++index;
        else if (name == "--delay") out.mock.delay = std::chrono::milliseconds(std::atoi(value)), ++index;
        else if (name == "--failures") out.mock.failures = std::atoi(value), ++index;
        else return false;
    }
    // The state has the number of dots, which is the length of a password
    return !(out.pam && out.stats);
}

} // namespace

int main(int argc, char **argv) {
    std::setlocale(LC_ALL, ""); // PAM's messages
    Arguments arguments;
    if (!parse(argc, argv, arguments)) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    std::string error;
    const auto app = wayland::WaylandApp::connect(&error);
    if (!app) {
        std::fprintf(stderr, "os-lock-preview: %s\n", error.c_str());
        return 1;
    }
    LockServices services(app->loop());
    services.start();
    const auto device = wayland::IprVulkanSurfaceBackend::createDevice();
    if (!device) {
        std::fprintf(stderr, "os-lock-preview: no Vulkan device can present to Wayland\n");
        return 1;
    }

    LockScreenOptions options;
    options.system = &services.system;
    options.mpris = &services.mpris;
    if (arguments.pam) options.auth = std::make_unique<PamAuthBackend>();
    else options.auth = std::make_unique<MockAuthBackend>(arguments.mock);
    options.onPower = [](PowerAction action) {
        constexpr const char *kNames[] = {"suspend", "reboot", "poweroff"};
        std::printf("power %s\n", kNames[int(action)]);
    };
    options.onUnlocked = [&] {
        std::printf("unlocked\n");
        app->quit();
    };
    auto controller = LockScreenController::create(app->loop(), std::move(options));

    auto host = LinuxHost::createWindow(
        *app, {.title = "잠금 화면", .appId = "os-lock-preview", .size = {1280, 800}, .minimumSize = {720, 560}, .maximumSize = {}, .opaque = true},
        std::make_unique<wayland::IprVulkanSurfaceBackend>(device), [&] { return controller; }
    );
    host->setKeyHandler([&](const wayland::KeyInput &key) { return controller->handleKey(key); });
    host->setCloseHandler([&] { app->quit(); });
    host->show();

    std::unique_ptr<wayland::EventLoop::Watch> console;
    if (arguments.stats) {
        console = app->loop().watch(STDIN_FILENO, EPOLLIN, [&](uint32_t) {
            char buffer[64];
            const ssize_t size = read(STDIN_FILENO, buffer, sizeof(buffer));
            if (!answerStats({buffer, size > 0 ? size_t(size) : 0}, *app, *host, *controller)) app->quit();
        });
    }
    const int code = app->run();
    if (!app->connectionError().empty()) std::fprintf(stderr, "os-lock-preview: %s\n", app->connectionError().c_str());
    console.reset();
    host.reset();
    controller.reset();
    return code;
}
