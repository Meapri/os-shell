// os-lock   locks the session (ext-session-lock-v1) until the user's password is given.
//
// Only the right password opens it. Whatever else ends this process, the compositor keeps the session locked.
#include "lock_screen_controller.hpp"
#include "stats_console.hpp"

#include "UiUiLinux/IprVulkanSurfaceBackend.h"
#include "UiUiLinux/SessionLock.h"
#include "UiUiLinux/UiUiLinuxHost.h"
#include "UiUiLinux/WaylandApp.h"

#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#include <clocale>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using namespace uiui;
using namespace os_lock;

namespace {

constexpr const char *kUsage =
    "usage: os-lock [--light | --dark] [--mock-password TEXT [--stats]]\n"
    "  --light, --dark   instead of following the desktop\n"
    "For automated tests in a private compositor only:\n"
    "  --mock-password   this unlocks, and PAM is not asked. It is visible to every process.\n"
    "  --stats           report events, and answer stats, state and controls on stdin\n";

struct Arguments {
    std::optional<std::string> mockPassword;
    std::optional<bool> light;
    bool stats = false;
};

bool parse(int argc, char **argv, Arguments &out) {
    for (int index = 1; index < argc; ++index) {
        const std::string_view name = argv[index];
        if (name == "--light") out.light = true;
        else if (name == "--dark") out.light = false;
        else if (name == "--stats") out.stats = true;
        else if (name == "--mock-password" && index + 1 < argc) out.mockPassword = argv[++index];
        else return false;
    }
    // An empty password is never submitted: nothing would unlock. And see answerStats.
    return out.mockPassword ? !out.mockPassword->empty() : !out.stats;
}

// Held for as long as this process has the session locked.
class InstanceLock {
public:
    InstanceLock() {
        const char *directory = std::getenv("XDG_RUNTIME_DIR");
        if (!directory) return;
        fd_ = open((std::string(directory) + "/os-lock.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        // Without the file the compositor still refuses a second lock.
        taken_ = fd_ >= 0 && flock(fd_, LOCK_EX | LOCK_NB) < 0 && errno == EWOULDBLOCK;
    }
    ~InstanceLock() { release(); }
    InstanceLock(const InstanceLock &) = delete;
    InstanceLock &operator=(const InstanceLock &) = delete;

    bool isTaken() const { return taken_; }
    void release() {
        if (fd_ >= 0) close(fd_);
        fd_ = -1;
    }

private:
    int fd_ = -1;
    bool taken_ = false;
};

void ignoreSignals() {
    for (const int signal : {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGUSR1, SIGUSR2, SIGPIPE}) std::signal(signal, SIG_IGN);
}

class Locker {
public:
    Locker(wayland::WaylandApp &app, LockServices &services, std::shared_ptr<ipr::vulkan::Device> device,
           InstanceLock &instance, const Arguments &arguments)
        : app_(app), services_(services), device_(std::move(device)), instance_(instance), arguments_(arguments) {}

    ~Locker() { app_.setOutputsChangedHandler({}); }

    // False when the session cannot be locked, or already is.
    bool lock() {
        lock_ = wayland::SessionLock::acquire(app_);
        if (!lock_ || lock_->isFinished()) return false;
        lock_->setLockedHandler([this] {
            report("locked");
            if (authenticated_) open();
        });
        lock_->setFinishedHandler([this] {
            std::fprintf(stderr, "os-lock: the compositor ended the lock\n");
            app_.quit(1);
        });
        app_.setOutputsChangedHandler([this] { coverOutputs(); });
        coverOutputs();
        return true;
    }

    void answer(std::string_view command) {
        for (const auto &[name, screen] : screens_) {
            std::printf("screen %s shown=%d\n", name.c_str(), screen.host->isShown());
            answerStats(command, app_, *screen.host, *screen.controller);
        }
    }

private:
    struct Screen {
        std::shared_ptr<LockScreenController> controller;
        std::unique_ptr<LinuxHost> host; // goes first
    };

    // A screen outlives its monitor: whoever unplugs one does not get rid of its cooldown.
    void coverOutputs() {
        if (opened_ || lock_->isFinished()) return;
        for (const auto &output : app_.outputs()) {
            if (output.name.empty()) continue; // not described yet
            auto &screen = screens_[output.name];
            if (!screen.host) screen = makeScreen(output.name);
            screen.host->show();
        }
    }

    Screen makeScreen(const std::string &output) {
        LockScreenOptions options;
        options.system = &services_.system;
        options.mpris = &services_.mpris;
        options.light = arguments_.light;
        if (arguments_.mockPassword) options.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{.password = *arguments_.mockPassword});
        else options.auth = std::make_unique<PamAuthBackend>();
        options.onUnlocked = [this] {
            authenticated_ = true;
            // Before the compositor confirms the lock it cannot be opened. The locked handler does it then.
            if (lock_->isLocked()) open();
        };
        Screen screen;
        screen.controller = LockScreenController::create(app_.loop(), std::move(options));
        screen.host = LinuxHost::createLockScreen(
            app_, *lock_, output, std::make_unique<wayland::IprVulkanSurfaceBackend>(device_),
            [&] { return screen.controller; }
        );
        screen.host->setKeyHandler([controller = screen.controller.get()](const wayland::KeyInput &key) {
            return controller->handleKey(key);
        });
        return screen;
    }

    void open() {
        if (std::exchange(opened_, true)) return;
        lock_->unlock();
        instance_.release(); // the next one may lock while this process still cleans up
        report("unlocked");
        app_.quit(0);
    }

    void report(const char *event) const {
        if (arguments_.stats) std::printf("%s after %.0f ms\n", event, (wayland::monotonicSeconds() - start_) * 1000);
    }

    wayland::WaylandApp &app_;
    LockServices &services_;
    // Before everything that draws with it
    std::shared_ptr<ipr::vulkan::Device> device_;
    InstanceLock &instance_;
    const Arguments &arguments_;
    double start_ = wayland::monotonicSeconds();
    std::unique_ptr<wayland::SessionLock> lock_;
    std::map<std::string, Screen> screens_;
    bool authenticated_ = false, opened_ = false;
};

} // namespace

int main(int argc, char **argv) {
    std::setlocale(LC_ALL, ""); // PAM's messages
    Arguments arguments;
    if (!parse(argc, argv, arguments)) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    InstanceLock instance;
    if (instance.isTaken()) return 0;

    std::string error;
    const auto app = wayland::WaylandApp::connect(&error);
    if (!app) {
        std::fprintf(stderr, "os-lock: %s\n", error.c_str());
        return 1;
    }
    // Everything that can fail comes before the lock: nobody could open it without a screen.
    auto device = wayland::IprVulkanSurfaceBackend::createDevice();
    if (!device) {
        std::fprintf(stderr, "os-lock: no Vulkan device can present to Wayland\n");
        return 1;
    }
    LockServices services(app->loop());
    services.start();

    ignoreSignals();
    Locker locker(*app, services, std::move(device), instance, arguments);
    if (!locker.lock()) {
        std::fprintf(stderr, "os-lock: %s\n", app->hasSessionLock() ? "the session is already locked" : "the compositor has no ext-session-lock-v1");
        return 1;
    }

    std::unique_ptr<wayland::EventLoop::Watch> console;
    if (arguments.stats) {
        console = app->loop().watch(STDIN_FILENO, EPOLLIN, [&](uint32_t) {
            char buffer[64];
            const ssize_t size = read(STDIN_FILENO, buffer, sizeof(buffer));
            if (size > 0) locker.answer({buffer, size_t(size)});
            else console.reset();
        });
    }
    const int code = app->run();
    if (!app->connectionError().empty()) std::fprintf(stderr, "os-lock: %s\n", app->connectionError().c_str());
    return code;
}
