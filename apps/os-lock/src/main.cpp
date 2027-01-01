// os-lock   locks the session (ext-session-lock-v1) until the user's password is given, or runs as a
//           native greetd greeter (--greeter) on overlay layer surfaces.
//
// In session-lock mode, only the right password opens it. Whatever else ends this process, the compositor
// keeps the session locked.
#include "clock_shape.hpp"
#include "greetd_auth.hpp"
#include "held_output.hpp"
#include "lock_screen_controller.hpp"
#include "lumen_id_client.hpp"
#include "minute_clock.hpp"
#include "silk_wallpaper_view.hpp"
#include "stats_console.hpp"
#include "view_helpers.hpp"

#include "UiUiLinux/IprVulkanSurfaceBackend.h"
#include "UiUiLinux/SessionLock.h"
#include "UiUiLinux/UiUiLinuxHost.h"
#include "UiUiLinux/WaylandApp.h"
#include "os_services/paths.hpp"
#include "os_shell/core/wallpaper_panel.hpp"

#include <fcntl.h>
#include <malloc.h>
#include <pwd.h>
#include <sys/epoll.h>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <clocale>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace uiui;
using namespace os_lock;

namespace {

constexpr const char *kDefaultGreeterThemeFile = "/var/lib/os-greeter/theme";

constexpr const char *kUsage =
    "usage: os-lock [--greeter] [--user NAME] [--session-cmd CMD] [--theme-file PATH]\n"
    "               [--light | --dark] [--no-lumen-id] [--lumen-id-socket PATH] [--before-sleep]\n"
    "               [--mock-password TEXT] [--mock-lumen-id MODE] [--stats]\n"
    "  --greeter         run as a greetd greeter on fullscreen overlay panels\n"
    "  --user NAME       target username (defaults to lowest-UID human user in --greeter mode)\n"
    "  --session-cmd CMD session command for greetd start_session (repeatable or space-separated)\n"
    "  --theme-file PATH read initial light/dark from PATH (default /var/lib/os-greeter/theme in --greeter)\n"
    "  --light, --dark   instead of following the desktop or theme file\n"
    "  --no-lumen-id     disable automatic Lumen ID IR facial recognition\n"
    "  --before-sleep    do not look for a face until the machine has slept\n"
    "  --lumen-id-socket override lumen-idd socket path\n"
    "For automated tests in a private compositor only:\n"
    "  --mock-password   this unlocks, and PAM/greetd is not asked. It is visible to every process.\n"
    "  --mock-lumen-id   simulate Lumen ID (matched|not-recognized|timeout|scanning|unavailable)\n"
    "  --stats           report events, and answer stats, state and controls on stdin (with --mock-password or --greeter)\n";

struct Arguments {
    std::optional<std::string> mockPassword;
    std::optional<MockBiometricClient::Mode> mockLumenId;
    std::optional<std::string> lumenIdSocket;
    std::optional<bool> light;
    std::optional<std::string> user;
    std::optional<std::string> themeFile;
    std::vector<std::string> sessionCmd;
    bool greeter = false;
    bool noLumenId = false;
    bool beforeSleep = false;
    bool stats = false;
};

bool parse(int argc, char **argv, Arguments &out) {
    std::vector<std::string> rawSessionCmd;
    for (int index = 1; index < argc; ++index) {
        const std::string_view name = argv[index];
        if (name == "--light") out.light = true;
        else if (name == "--dark") out.light = false;
        else if (name == "--greeter") out.greeter = true;
        else if (name == "--no-lumen-id") out.noLumenId = true;
        else if (name == "--before-sleep") out.beforeSleep = true;
        else if (name == "--stats") out.stats = true;
        else if (name == "--mock-password" && index + 1 < argc) out.mockPassword = argv[++index];
        else if (name == "--mock-lumen-id" && index + 1 < argc) {
            const auto mode = MockBiometricClient::parseMode(argv[++index]);
            if (!mode) return false;
            out.mockLumenId = *mode;
        }
        else if (name == "--lumen-id-socket" && index + 1 < argc) out.lumenIdSocket = argv[++index];
        else if (name == "--user" && index + 1 < argc) out.user = argv[++index];
        else if (name == "--theme-file" && index + 1 < argc) out.themeFile = argv[++index];
        else if (name == "--session-cmd" && index + 1 < argc) rawSessionCmd.emplace_back(argv[++index]);
        else return false;
    }
    if (rawSessionCmd.size() == 1) {
        std::istringstream stream(rawSessionCmd.front());
        for (std::string token; stream >> token;) out.sessionCmd.push_back(std::move(token));
        if (out.sessionCmd.empty()) return false;
    } else if (rawSessionCmd.size() > 1) {
        out.sessionCmd = std::move(rawSessionCmd);
    }
    if (out.user && out.user->empty()) return false;
    if (out.themeFile && out.themeFile->empty()) return false;
    if (out.mockPassword && out.mockPassword->empty()) return false;
    if (out.lumenIdSocket && out.lumenIdSocket->empty()) return false;
    // --mock-lumen-id is test-only (requires --mock-password or --greeter).
    if (out.mockLumenId && !out.mockPassword && !out.greeter) return false;
    // --stats is allowed with --mock-password or --greeter, not with real PAM lock sessions.
    if (out.stats && !out.mockPassword && !out.greeter) return false;
    return true;
}

std::string currentProcessUser() {
    if (const passwd *pw = getpwuid(getuid()); pw && pw->pw_name) return pw->pw_name;
    return {};
}

// Tells os-shell what comes, without waiting for it or for an answer: nothing may hold up the way out.
void tellShell(std::string_view command) {
    std::string path;
    if (const char *overridePath = std::getenv("OS_SHELL_SOCKET"); overridePath && *overridePath) {
        path = overridePath;
    } else if (const char *runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime) {
        path = std::string(runtime) + "/os-shell.sock";
    }
    if (path.empty()) return;

    sockaddr_un address{};
    if (path.size() >= sizeof(address.sun_path)) return;
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    if (::connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0) {
        const std::string line = std::string(command) + '\n';
        (void)::send(fd, line.data(), line.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
    }
    ::close(fd);
}

// What Hyprland says to that, within 0.1 s. Empty where there is none.
std::string askCompositor(std::string_view question) {
    const char *runtime = std::getenv("XDG_RUNTIME_DIR"), *instance = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (!runtime || !instance) return {};
    const std::string path = std::string(runtime) + "/hypr/" + instance + "/.socket.sock";
    sockaddr_un address{};
    if (path.size() >= sizeof(address.sun_path)) return {};
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return {};
    const timeval limit{0, 100000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    std::string answer;
    if (::connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0 &&
        ::send(fd, question.data(), question.size(), MSG_NOSIGNAL) == ssize_t(question.size())) {
        char buffer[256];
        for (ssize_t size; answer.size() < 4096 && (size = ::recv(fd, buffer, sizeof(buffer), 0)) > 0;) answer.append(buffer, size_t(size));
    }
    ::close(fd);
    return answer;
}

// True only when Hyprland says that nobody has locked the session. Behind a lock that failed, and at boot, the desktop
// must not come into view, so everything else counts as locked.
bool isSessionOpen() {
    const auto answer = askCompositor("j/locked");
    return answer.find("false") != std::string::npos && answer.find("true") == std::string::npos;
}

// The shade over the wallpaper of each monitor, 0 to 1: "DP-1=140 HDMI-A-1=0", in thousandths. None without liquid-glass-engine.
std::map<std::string, float> wallpaperShades() {
    std::map<std::string, float> shades;
    std::istringstream words(askCompositor("/repl return hl.plugin.lumen_glass.stats().wallpaper_shade"));
    for (std::string word; words >> word;) {
        std::erase(word, '"');
        const auto at = word.find('=');
        int thousandths = -1;
        if (at == 0 || at == std::string::npos) continue;
        std::from_chars(word.data() + at + 1, word.data() + word.size(), thousandths);
        if (thousandths >= 0 && thousandths <= 500) shades[word.substr(0, at)] = float(thousandths) / 1000;
    }
    return shades;
}

// Held for as long as this process has the session locked (or owns the greeter runtime dir).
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

int setupGreeterSignals() {
    std::signal(SIGPIPE, SIG_IGN);
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    if (sigprocmask(SIG_BLOCK, &mask, nullptr) != 0) return -1;
    return signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
}

bool readInitialLightTheme(const Arguments &arguments) {
    if (arguments.themeFile || arguments.greeter) {
        const std::string path = arguments.themeFile.value_or(kDefaultGreeterThemeFile);
        const auto text = os_services::readFile(path);
        // Greeter falls back to dark if the theme file is unreadable.
        return text && os_services::trim(*text) == "light";
    }
    const auto text = os_services::readFile(os_services::paths::stateDir() + "/system-theme");
    return !text || os_services::trim(*text) != "dark";
}

class Locker {
    // The controls are out of the way before the desktop comes, but nobody waits for it
    static constexpr std::chrono::milliseconds kLeave{110}, kLongestWait{150}, kDissolve{180};
    // The way in: the controls settle on the cover (LockScreenController::arrive), which hides the desktop after 0.21 s. Once
    // all of them are seen the lock's own surfaces get their picture, which they have ready, and go on with the movement.
    static constexpr std::chrono::milliseconds kCover{215}, kLongestFrame{60};
    static constexpr std::chrono::milliseconds kLongestHang{250};
    static constexpr std::chrono::milliseconds kQuiet{2000}; // nothing moves by then, or not much
    // Of a screen that could not be shown: 3 s in all
    static constexpr std::chrono::milliseconds kFirstRetry{100};
    static constexpr int kMostRetries = 5;
    // Not 0: the picture would be uploaded when it is first seen, in the middle of the animation
    static constexpr double kUnseen = .004;

public:
    Locker(wayland::WaylandApp &app, LockServices &services, InstanceLock &instance, const Arguments &arguments,
           bool initialLight, std::string targetUser)
        : app_(app), services_(services), instance_(instance), arguments_(arguments), initialLight_(initialLight),
          targetUser_(std::move(targetUser)) {
        if (!arguments_.noLumenId) {
            if (arguments_.mockLumenId) {
                biometric_ = std::make_unique<MockBiometricClient>(
                    app_.loop(), MockBiometricClient::Options{.mode = *arguments_.mockLumenId}
                );
            } else if (!arguments_.mockPassword || arguments_.lumenIdSocket) {
                LumenIdSocketClient::Options opts;
                if (arguments_.lumenIdSocket) opts.socketPath = *arguments_.lumenIdSocket;
                opts.user = targetUser_.empty() ? currentProcessUser() : targetUser_;
                opts.issueApproval = arguments_.greeter;
                biometric_ = std::make_unique<LumenIdSocketClient>(app_.loop(), std::move(opts));
            }
        }
    }

    ~Locker() {
        if (biometric_) biometric_->cancel();
        app_.setOutputsChangedHandler({});
    }

    // Pre-builds the initial lock screen controller(s) and starts painting the wallpaper in the background while Vulkan initializes.
    void prepare() {
        makesWay_ = !arguments_.greeter && !arguments_.beforeSleep && isSessionOpen();
        if (!arguments_.greeter) shades_ = wallpaperShades();
        for (const auto &output : app_.outputs()) {
            if (output.name.empty()) continue;
            auto &screen = screens_[output.name];
            if (screen.controller) continue;
            std::shared_ptr<SilkPrefetch> prefetch;
            const double scale = output.scale > 0 ? output.scale : 1.0;
            const int pxW = int(std::lround(output.size.width * scale));
            const int pxH = int(std::lround(output.size.height * scale));
            if (pxW > 0 && pxH > 0) {
                prefetch = std::make_shared<SilkPrefetch>();
                prefetch->start(pxW, pxH, initialLight_, shadeOn(output.name).of(initialLight_));
                if (makesWay_) {
                    // Share the single pre-rendered wallpaper buffer between the cover and the lock surface:
                    // avoids rendering the same 1920x1200 wallpaper twice on startup and cuts peak RAM in half.
                    prefetched_[output.name] = prefetch;
                }
            }
            screen.controller = makeController(output.name, std::move(prefetch));
        }
    }

    // False when the session cannot be locked, or already is.
    bool lock(std::shared_ptr<ipr::vulkan::Device> device) {
        device_ = std::move(device);
        start_ = wayland::monotonicSeconds();
        // Who closes the lid wants no show, and the machine only sleeps once the lock covers everything
        const bool flows = makesWay_ && app_.capabilities().layerShell && isSessionOpen();
        lock_ = wayland::SessionLock::acquire(app_);
        if (!lock_ || lock_->isFinished()) return false;
        lock_->setLockedHandler([this] {
            report("locked");
            if (stage_ != Stage::Covered) cover(); // no screen is on
            hangCurtains();
            if (authenticated_) {
                open();
                return;
            }
            // Who closes the lid would open it again
            if (biometric_ && !arguments_.beforeSleep && !std::exchange(scanning_, true)) {
                app_.loop().post([this] {
                    if (!opened_) biometric_->startScan();
                });
            }
            startServices();
        });
        lock_->setFinishedHandler([this] {
            std::fprintf(stderr, "os-lock: the compositor ended the lock\n");
            app_.quit(1);
        });
        app_.setOutputsChangedHandler([this] { outputsChanged(); });
        if (!flows || !closeCurtains()) cover();
        return true;
    }

    // False when the compositor does not support zwlr_layer_shell_v1.
    bool startGreeter(std::shared_ptr<ipr::vulkan::Device> device) {
        if (!app_.capabilities().layerShell) return false;
        device_ = std::move(device);
        start_ = wayland::monotonicSeconds();
        app_.setOutputsChangedHandler([this] { outputsChanged(); });
        coverOutputs();
        // Wait for initial layer surface configure + frame 1 presentation, then start SystemControlService (no MPRIS).
        app_.roundtrip();
        report("greeter");
        if (!std::exchange(servicesStarted_, true)) {
            app_.loop().post([this] {
                if (!opened_) {
                    services_.start(/*withMpris=*/false);
                    if (biometric_) biometric_->startScan();
                    malloc_trim(0);
                }
            });
        }
        return true;
    }

    // The compositor was told to unlock the session, or greetd has started it
    bool isOpen() const { return opened_ && (!lock_ || !lock_->isLocked()); }

    void answer(std::string_view command) {
        for (const auto &[name, screen] : screens_) {
            if (!screen.host || !screen.controller) continue;
            std::printf("screen %s shown=%d\n", name.c_str(), screen.host->isShown());
            answerStats(command, app_, *screen.host, *screen.controller);
        }
    }

private:
    struct Screen {
        std::shared_ptr<LockScreenController> controller;
        std::unique_ptr<LinuxHost> host; // goes first
        HeldOutput *output = nullptr;    // the host's, of a lock
    };
    // The lock screen's wallpaper once more, on a panel above the desktop. The lock opens onto the same picture, which
    // then dissolves: a lock surface itself can only be there or be gone.
    struct Curtain {
        std::shared_ptr<SilkWallpaperView> silk;
        std::unique_ptr<LinuxHost> host;                      // goes first
        wayland::IprVulkanSurfaceBackend *backend = nullptr; // the host's
        // Or its monitor is gone
        bool isDrawn() const { return !host->isShown() || host->surface().isMapped(); }
    };
    // The whole lock screen once more, on such a panel, before there is a lock surface. Nobody can do anything with it.
    struct Cover {
        std::shared_ptr<LockScreenController> controller;
        std::unique_ptr<LinuxHost> host;                      // goes first
        wayland::IprVulkanSurfaceBackend *backend = nullptr; // the host's
        bool isDrawn() const { return !host->isShown() || host->surface().isMapped(); }
    };
    struct NoAuth final : AuthBackend {
        AuthResult authenticate(Secret) override { return {AuthResult::Outcome::Unavailable, ""}; }
    };

    // The lock is taken: no key and no click reaches the session any more. Until a lock surface has its first frame
    // the compositor still draws the desktop, and only then confirms the lock. In that time the bar and the windows go
    // into the middle of the screen, by the shell and the compositor, and the lock screen settles in front of them, on the
    // same wallpaper: the cover first, and its lock surface goes on from there.
    enum class Stage { Hanging, Closing, Covered };

    // False when there is nothing to close
    bool closeCurtains() {
        try {
            for (const auto &output : app_.outputs()) {
                if (output.name.empty()) continue;
                std::shared_ptr<SilkPrefetch> prefetch;
                if (const auto found = prefetched_.find(output.name); found != prefetched_.end()) prefetch = std::move(found->second);
                auto &cover = covers_[output.name];
                cover.controller = makeController(output.name, std::move(prefetch), true);
                cover.host = makePanel(output.name, cover.controller, cover.backend);
                cover.controller->veil(kUnseen);
                cover.host->setAppearance(initialLight_ ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
                cover.host->show();
            }
        } catch (const std::exception &error) {
            std::fprintf(stderr, "os-lock: %s\n", error.what());
            covers_.clear();
        }
        if (covers_.empty()) return false;
        // Must enter Hanging before showScreen(): showScreen() releases HeldOutput when stage_ == Covered.
        stage_ = Stage::Hanging;
        for (const auto &output : app_.outputs()) { // all but their picture on the screen, while nothing moves yet
            if (!output.name.empty()) showScreen(output.name);
        }
        stageTimer_.start(std::chrono::milliseconds(4), std::chrono::milliseconds(4));
        return true;
    }

    void advance() {
        if (stage_ == Stage::Closing) return follow();
        if (stage_ != Stage::Hanging) return stageTimer_.stop();
        if (!std::ranges::all_of(covers_, [](const auto &entry) { return entry.second.isDrawn(); })) {
            if (wayland::monotonicSeconds() - start_ > std::chrono::duration<double>(kLongestHang).count()) cover();
            return;
        }
        stage_ = Stage::Closing;
        closing_ = wayland::monotonicSeconds();
        report("closing");
        tellShell("concealDesktop");
        for (const auto &[name, cover] : covers_) {
            cover.controller->arrive(0);
        }
        drawn_ = framesDrawn();
        stageTimer_.start(std::chrono::milliseconds(1), std::chrono::milliseconds(1));
        startServices(); // while the cover is hardly seen: it takes some frames, and the lock screen has something to say
    }

    uint64_t framesDrawn() const { return covers_.empty() ? 0 : covers_.begin()->second.host->surface().stats().updates; }

    // The movement begins with a frame of the cover, and the lock takes over right after another one, in its place: in
    // between, that step of the movement would be too short or too long, and is seen.
    void follow() {
        const double now = wayland::monotonicSeconds();
        const auto after = [now](double since, std::chrono::milliseconds time) { return now - since > std::chrono::duration<double>(time).count(); };
        if (std::exchange(drawn_, framesDrawn()) != drawn_) {
            if (moving_ == 0) moving_ = now;
            if (after(moving_, kCover)) return cover();
        }
        if (after(closing_, kCover + kLongestFrame)) cover(); // the screen went off
    }

    // SystemControlService (battery/Wi-Fi/D-Bus) and MPRIS
    void startServices() {
        if (std::exchange(servicesStarted_, true)) return;
        app_.loop().post([this] {
            if (opened_) return;
            services_.start(/*withMpris=*/true);
            malloc_trim(0);
        });
    }

    void cover() {
        stageTimer_.stop();
        if (std::exchange(stage_, Stage::Covered) == Stage::Closing) {
            const double since = wayland::monotonicSeconds() - (moving_ > 0 ? moving_ : closing_);
            for (const auto &output : app_.outputs()) {
                const auto screen = screens_.find(output.name);
                // The next frame, where the cover would have it
                if (screen != screens_.end() && screen->second.controller) screen->second.controller->arrive(since + 1 / output.refreshHz);
            }
        } else {
            covers_.clear(); // not drawn in time, or not wanted
        }
        prefetched_.clear();
        coverOutputs();
    }

    void outputsChanged() {
        failures_ = 0;
        coverOutputs();
    }

    // A screen outlives its monitor: whoever unplugs one does not get rid of its cooldown.
    void coverOutputs() {
        if (opened_ || stage_ != Stage::Covered || (!arguments_.greeter && (!lock_ || lock_->isFinished()))) return;
        bool any = false, all = true;
        for (const auto &output : app_.outputs()) {
            if (output.name.empty()) continue; // not described yet
            const bool shown = showScreen(output.name);
            any |= shown, all &= shown;
        }
        if (all) {
            failures_ = 0;
            retry_.stop();
        } else if (failures_ < kMostRetries) {
            retry_.start(kFirstRetry * (1 << failures_++));
        } else if (!any) {
            // Nobody could unlock this one. It ends with the session locked, and os-lock-boot starts the next.
            std::fprintf(stderr, "os-lock: no screen can show the lock\n");
            app_.quit(1);
        }
    }

    // False when it fails, as it may while its monitor is being unplugged. The other screens stay, and so does the cooldown.
    bool showScreen(const std::string &name) {
        auto &screen = screens_[name];
        try {
            if (!screen.controller) screen.controller = makeController(name, {});
            if (!screen.host) attachHost(name, screen);
            if (stage_ == Stage::Covered && screen.output) screen.output->release();
            screen.host->show();
            return screen.host->isShown();
        } catch (const std::exception &error) {
            std::fprintf(stderr, "os-lock: %s: %s\n", name.c_str(), error.what());
        }
        screen.output = nullptr;
        screen.host.reset();
        if (!screen.controller) screens_.erase(name);
        return false;
    }

    SilkShade shadeOn(const std::string &output) const {
        SilkShade shade;
        if (const auto found = shades_.find(output); found != shades_.end()) (initialLight_ ? shade.onLight : shade.onDark) = found->second;
        if (ownPicture_) shade.onLight = shade.onDark = shade.of(initialLight_ || !shades_.contains(output)); // the same in the light and the dark
        return shade;
    }

    std::shared_ptr<LockScreenController> makeController(
        const std::string &output, std::shared_ptr<SilkPrefetch> prefetch, bool cover = false
    ) {
        LockScreenOptions options;
        options.system = &services_.system;
        options.mpris = arguments_.greeter ? nullptr : &services_.mpris;
        options.greeterMode = arguments_.greeter;
        options.user = targetUser_;
        options.biometricAutoStart = false;
        options.biometricSoon = makesWay_ && biometric_ && biometric_->isLikely();
        if (!cover) {
            options.biometric = biometric_.get();
            options.biometricPrimary = !primaryBiometricAssigned_;
        }
        if (arguments_.greeter || arguments_.themeFile) {
            options.light = initialLight_;
        } else {
            options.light = arguments_.light;
            options.initialLight = initialLight_;
        }
        options.silkPrefetch = std::move(prefetch);
        options.silkShade = shadeOn(output);
        if (cover) {
            options.auth = std::make_unique<NoAuth>();
            return LockScreenController::create(app_.loop(), std::move(options));
        }
        if (!arguments_.greeter) {
            options.leaveDuration = kLeave;
            options.onEngaged = [this] { hangCurtains(); };
            options.onLeaving = [this] { leave(); };
        }
        if (arguments_.mockPassword) {
            options.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{.password = *arguments_.mockPassword});
        } else if (arguments_.greeter) {
            GreetdAuthBackend::Options greetd;
            greetd.user = targetUser_;
            if (!arguments_.sessionCmd.empty()) greetd.sessionCmd = arguments_.sessionCmd;
            options.auth = std::make_unique<GreetdAuthBackend>(std::move(greetd));
        } else {
            options.auth = std::make_unique<PamAuthBackend>();
        }
        options.onUnlocked = [this] {
            authenticated_ = true;
            if (arguments_.greeter) {
                open();
                return;
            }
            // Before the compositor confirms the lock it cannot be opened. The locked handler does it then.
            if (lock_->isLocked()) open();
        };
        auto controller = LockScreenController::create(app_.loop(), std::move(options));
        primaryBiometricAssigned_ = true;
        return controller;
    }

    // The right password was given. While the controls fade, everything behind the lock gets ready for its end.
    void leave() {
        openBy_ = std::chrono::steady_clock::now() + kLeave + kLongestWait;
        for (const auto &[name, screen] : screens_) { // where nobody typed
            if (screen.controller) screen.controller->leave();
        }
        prepare_.start(kLeave / 3);
        hangCurtains();
    }

    // Below the lock, where nobody sees them yet. A new one and its first frame take 0.1 s, longer than any animation may
    // stand still: that of the face, or of the first character. So they hang there from the start, and are what is left of
    // the covers, if there were any. Again with everybody who comes: there may be another monitor. Not before the lock is
    // there: a cover may still be seen.
    void hangCurtains() {
        if (!lock_ || !lock_->isLocked() || lock_->isFinished() || !app_.capabilities().layerShell) return;
        try {
            for (auto &[name, cover] : std::exchange(covers_, {})) {
                curtains_[name] = {cover.controller->becomeCurtain(), std::move(cover.host), cover.backend};
            }
            for (const auto &[name, screen] : screens_) {
                if (!screen.host || !screen.host->isShown()) continue;
                const bool light = screen.controller->state().light;
                auto found = curtains_.find(name);
                if (found == curtains_.end()) found = curtains_.emplace(name, makeCurtain(name)).first;
                found->second.host->setAppearance(light ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
                found->second.host->show();
            }
        } catch (const std::exception &error) {
            // The lock opens all the same, without a crossfade
            std::fprintf(stderr, "os-lock: %s\n", error.what());
            curtains_.clear();
        }
        trim_.start(kQuiet);
    }

    // A cover needed glass, text and more, 0.1 GB of it. Its picture stays, and all that takes long to make.
    void trimCurtains() {
        for (const auto &[name, curtain] : curtains_) curtain.backend->vulkanRenderer().trimTransientResources();
        malloc_trim(0);
    }

    Curtain makeCurtain(const std::string &output) {
        Curtain curtain;
        curtain.silk = std::make_shared<SilkWallpaperView>();
        curtain.silk->assemble();
        curtain.silk->setShade(shadeOn(output));
        auto controller = std::make_shared<ViewController>();
        controller->setView(curtain.silk);
        curtain.host = makePanel(output, std::move(controller), curtain.backend);
        return curtain;
    }

    // Above the desktop, and below a lock. The compositor knows it by its name (liquid-glass-engine).
    std::unique_ptr<LinuxHost> makePanel(
        const std::string &output, std::shared_ptr<ViewController> controller, wayland::IprVulkanSurfaceBackend *&backend
    ) {
        wayland::LayerConfig config;
        config.nameSpace = "os-lock-curtain";
        config.output = output;
        config.layer = wayland::Layer::Overlay;
        config.anchors = wayland::AnchorTop | wayland::AnchorBottom | wayland::AnchorLeft | wayland::AnchorRight;
        config.size = {0, 0};
        config.exclusiveZone = -1;
        config.keyboard = wayland::KeyboardInteractivity::None;
        auto drawing = std::make_unique<wayland::IprVulkanSurfaceBackend>(device_);
        backend = drawing.get();
        auto host = LinuxHost::createPanel(app_, std::move(config), std::move(drawing), [&] { return controller; });
        host->setUsesCompositorGlass(false);
        // Clicks and keys belong to the desktop, or to the lock
        host->surface().setInputRegion(std::vector<wayland::Rect>{});
        return host;
    }

    void attachHost(const std::string &output, Screen &screen) {
        if (arguments_.greeter) {
            wayland::LayerConfig config;
            config.nameSpace = "os-lock-greeter";
            config.output = output;
            config.layer = wayland::Layer::Overlay;
            config.anchors = wayland::AnchorTop | wayland::AnchorBottom | wayland::AnchorLeft | wayland::AnchorRight;
            config.size = {0, 0};
            config.exclusiveZone = -1;
            config.keyboard = wayland::KeyboardInteractivity::Exclusive;
            screen.host = LinuxHost::createPanel(
                app_, std::move(config), std::make_unique<wayland::IprVulkanSurfaceBackend>(device_),
                [&] { return screen.controller; }
            );
            screen.host->setUsesCompositorGlass(false);
        } else {
            auto held = std::make_unique<HeldOutput>(device_);
            screen.output = held.get();
            screen.host = LinuxHost::createLockScreen(app_, *lock_, output, std::move(held), [&] { return screen.controller; });
        }
        screen.host->setKeyHandler([controller = screen.controller.get()](const wayland::KeyInput &key) {
            return controller->handleKey(key);
        });
    }

    void open() {
        if (opened_) return;
        // Usually long drawn by now
        if (lock_ && !std::ranges::all_of(curtains_, [](const auto &entry) { return entry.second.isDrawn(); }) && std::chrono::steady_clock::now() < openBy_) {
            curtainTimer_.start(std::chrono::milliseconds(4));
            return;
        }
        opened_ = true;
        prepare_.stop();
        trim_.stop();
        if (biometric_) biometric_->cancel();
        if (lock_) {
            lock_->unlock(); // returns once the compositor has done it
            tellShell("revealDesktop");
        }
        instance_.release(); // the next one may lock while this process still cleans up
        report("unlocked");
        if (curtains_.empty()) {
            app_.quit(0);
            return;
        }
        for (const auto &[name, curtain] : curtains_) {
            View::animate(std::chrono::duration<double>(kDissolve).count(), 0, AnimationOptions(AnimationCurve::EaseOut),
                          [&silk = curtain.silk] { silk->setAlpha(0); });
        }
        // Not the end of the animation: a screen that is off gets no frames
        curtainTimer_.start(kDissolve + std::chrono::milliseconds(40));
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
    bool initialLight_ = false;
    std::string targetUser_;
    double start_ = wayland::monotonicSeconds();
    std::unique_ptr<BiometricClient> biometric_;
    std::unique_ptr<wayland::SessionLock> lock_;
    std::map<std::string, Screen> screens_;
    std::map<std::string, Curtain> curtains_; // by output
    std::map<std::string, Cover> covers_;     // the same
    // Before the lock opens it waits for the curtains, afterwards for their end
    wayland::Timer curtainTimer_{app_.loop(), [this] { opened_ ? app_.quit(0) : open(); }};
    std::chrono::steady_clock::time_point openBy_;
    // Not at once: the first frame of the leaving controls is the dearest, and the shell would draw its bar in the same
    // moment. That frame then came one refresh late, and the next one jumped.
    wayland::Timer prepare_{app_.loop(), [] { tellShell("revealDesktop prepare"); }};
    wayland::Timer trim_{app_.loop(), [this] { trimCurtains(); }};
    bool makesWay_ = false;
    Stage stage_ = Stage::Covered;
    double closing_ = 0, moving_ = 0;
    uint64_t drawn_ = 0; // frames of the first cover
    std::map<std::string, std::shared_ptr<SilkPrefetch>> prefetched_; // for the covers
    const bool ownPicture_ = !os_shell::core::wallpaperFile().empty();
    std::map<std::string, float> shades_; // by monitor, for the light or dark it starts in
    wayland::Timer stageTimer_{app_.loop(), [this] { advance(); }};
    wayland::Timer retry_{app_.loop(), [this] { coverOutputs(); }};
    int failures_ = 0;
    bool authenticated_ = false, opened_ = false, servicesStarted_ = false, scanning_ = false, primaryBiometricAssigned_ = false;
};

// Another code than 0 has os-lock-boot start the next one, which finds the session still locked; 2 is for the arguments.
int run(int argc, char **argv) {
    // Keep glibc to one malloc arena so worker/Vulkan/silk threads do not retain unnecessary private arenas.
    mallopt(M_ARENA_MAX, 1);
    std::setlocale(LC_ALL, ""); // PAM's messages
    Arguments arguments;
    if (!parse(argc, argv, arguments)) {
        std::fputs(kUsage, stderr);
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    // Block SIGTERM/SIGINT before spawning background threads in greeter mode so signalfd receives them cleanly.
    int greeterSigFd = -1;
    if (arguments.greeter) greeterSigFd = setupGreeterSignals();

    InstanceLock instance;
    if (instance.isTaken()) {
        if (greeterSigFd >= 0) close(greeterSigFd);
        return 0;
    }

    std::string targetUser = arguments.user.value_or(arguments.greeter ? discoverDefaultUser() : std::string{});

    // Create the Vulkan device concurrently with Wayland connection, silk pre-rendering, and controller setup.
    auto deviceFuture = std::async(std::launch::async, [] { return wayland::IprVulkanSurfaceBackend::createDevice(); });

    // Reading a picture of one's own takes as long. Only spawn when a custom wallpaper file is configured.
    std::future<std::shared_ptr<const uiui::Image>> wallpaperFuture;
    if (!os_shell::core::wallpaperFile().empty()) {
        wallpaperFuture = std::async(std::launch::async, os_shell::core::loadWallpaper);
    }

    // Measure the solid clock glyphs concurrently while Vulkan starts up.
    const auto clockFuture = std::async(std::launch::async, [] { clockSolidLayout(clockText(localTime(std::time(nullptr)))); });

    std::string error;
    const auto app = wayland::WaylandApp::connect(&error);
    if (!app) {
        std::fprintf(stderr, "os-lock: %s\n", error.c_str());
        if (greeterSigFd >= 0) close(greeterSigFd);
        return 1;
    }
    const bool initialLight = arguments.light.value_or(readInitialLightTheme(arguments));
    // Services are wired to the event loop now, but D-Bus/nmcli/MPRIS start asynchronously right after frame 1 / lock confirm.
    followGlassTint();
    LockServices services(app->loop());
    Locker locker(*app, services, instance, arguments, initialLight, std::move(targetUser));
    locker.prepare();

    // Everything that can fail comes before the lock: nobody could open it without a screen.
    auto device = deviceFuture.get();
    if (!device) {
        std::fprintf(stderr, "os-lock: no Vulkan device can present to Wayland\n");
        if (greeterSigFd >= 0) close(greeterSigFd);
        return 1;
    }

    std::unique_ptr<wayland::EventLoop::Watch> signalWatch;
    if (arguments.greeter) {
        if (greeterSigFd >= 0) {
            signalWatch = app->loop().watch(greeterSigFd, EPOLLIN, [&](uint32_t) {
                signalfd_siginfo info{};
                while (read(greeterSigFd, &info, sizeof(info)) == ssize_t(sizeof(info))) {}
                instance.release();
                app->quit(0);
            });
        }
        if (!locker.startGreeter(std::move(device))) {
            std::fprintf(stderr, "os-lock: the compositor has no zwlr_layer_shell_v1\n");
            signalWatch.reset();
            if (greeterSigFd >= 0) close(greeterSigFd);
            return 1;
        }
    } else {
        ignoreSignals();
        if (!locker.lock(std::move(device))) {
            std::fprintf(stderr, "os-lock: %s\n", app->hasSessionLock() ? "the session is already locked" : "the compositor has no ext-session-lock-v1");
            return 1;
        }
    }

    if (wallpaperFuture.valid()) {
        try {
            wallpaperFuture.get(); // painted by now: release raw decoded image so idle RSS stays minimal
        } catch (const std::exception &error) {
            std::fprintf(stderr, "os-lock: no wallpaper: %s\n", error.what());
        }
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
    int code = 1;
    try {
        code = app->run();
    } catch (const std::exception &error) {
        std::fprintf(stderr, "os-lock: %s\n", error.what());
    }
    // Whatever went wrong after that: once is enough to unlock
    if (locker.isOpen()) code = 0;
    signalWatch.reset();
    if (greeterSigFd >= 0) close(greeterSigFd);
    if (!app->connectionError().empty()) std::fprintf(stderr, "os-lock: %s\n", app->connectionError().c_str());
    return code;
}

} // namespace

int main(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception &error) {
        std::fprintf(stderr, "os-lock: %s\n", error.what());
        return 1;
    }
}
