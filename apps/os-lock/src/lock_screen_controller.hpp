// The lock screen, as the root view controller of any LinuxHost: a session lock surface, or a plain window.
//
//   LockServices services(app->loop());
//   services.start();
//   auto controller = LockScreenController::create(app->loop(), {
//       .system = &services.system, .mpris = &services.mpris,
//       .auth = std::make_unique<PamAuthBackend>(), .onUnlocked = [&] { lock->unlock(); }});
//   host->setKeyHandler([=](const wayland::KeyInput &key) { return controller->handleKey(key); });
//
// It follows the desktop's light or dark setting by itself, whatever the host's appearance is. At rest it
// wakes up once a minute.
#pragma once

#include "UiUi/Controllers/ViewController.h"
#include "UiUiLinux/EventLoop.h"
#include "UiUiLinux/InputEvents.h"
#include "os_services/mpris_service.hpp"
#include "os_services/system_control_service.hpp"
#include "lumen_id_client.hpp"
#include "pam_auth.hpp"
#include "power_bar.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace os_lock {

class SilkPrefetch;
class SilkWallpaperView;

// The services the lock screen needs, on the application's loop. The input method and sound are not among
// them, so no helper process runs while the screen is locked.
class LockServices {
public:
    explicit LockServices(uiui::wayland::EventLoop &loop);
    LockServices(uiui::wayland::EventLoop &loop, os_services::SystemControlService::Options options);
    void start(bool withMpris = true);

    os_services::SystemControlService system;
    os_services::MprisService mpris;

private:
    std::vector<std::unique_ptr<uiui::wayland::EventLoop::Watch>> watches_;
};

// Finds the lowest-UID human login account (1000 <= uid < 60000, login shell not ending in nologin/false).
std::string discoverDefaultUser();
// Resolves the display name (pw_gecos before first comma, falling back to pw_name) for a username.
std::string resolveUserDisplayName(const std::string &user);

struct LockScreenOptions {
    // Both may be null, and must outlive the controller
    os_services::SystemControlService *system = nullptr;
    os_services::MprisService *mpris = nullptr;
    std::unique_ptr<AuthBackend> auth = nullptr; // needed
    // After the right password, once the controls have faded away. The wallpaper stays. It may destroy the
    // controller, and is called even if the surface gets no more frames.
    std::function<void()> onUnlocked = {};
    // Somebody types, or a face was recognized: the lock may open soon. Called more than once.
    std::function<void()> onEngaged = {};
    // The controls begin to fade: `leaveDuration` later comes onUnlocked.
    std::function<void()> onLeaving = {};
    std::chrono::milliseconds leaveDuration{300};
    // The wallpaper starts as the desktop shows it, and `approach` moves closer to it
    bool startsAtDesktop = false;
    // Default: SystemControlService
    std::function<void(PowerAction)> onPower = {};
    // Default: what the keyboard's LED says
    std::optional<bool> capsLock = {};
    // Default: follow the desktop's light or dark setting
    std::optional<bool> light = {};
    // Used before SystemControlService::start() runs when services are started asynchronously after lock.
    std::optional<bool> initialLight = {};
    // Optional pre-rendered silk wallpaper for the first frame; consumed and freed on first upload.
    std::shared_ptr<SilkPrefetch> silkPrefetch = {};
    // Target UNIX username to resolve display name/avatar via getpwnam() instead of getuid() (e.g. under greetd).
    std::string user = {};
    // In greeter mode, MPRIS is disabled and hidden.
    bool greeterMode = false;
    // Optional Lumen ID biometric client (may outlive / be shared across multi-monitor controllers).
    BiometricClient *biometric = nullptr;
    // True on the primary controller responsible for triggering authenticateBiometric() on Matched.
    bool biometricPrimary = true;
    // Start scanning immediately upon controller creation (set false when Locker starts after frame 1).
    bool biometricAutoStart = true;
    // A scan starts soon after the lock screen came: the clock leaves room for it from the start, and has not to move then.
    bool biometricSoon = false;
    // A match that waits for a key says who was there then. Later, or after sleep, the face is looked at again.
    std::chrono::milliseconds biometricMatchLifetime{10000};
    // Default: how long the machine has slept since it started
    std::function<double()> secondsAsleep = {};
    // Default: the user of this process (or `user` when set), and ~/.face
    std::string userName = {}, avatarPath = {};
};

class LockScreenController final : public uiui::ViewController {
public:
    static std::shared_ptr<LockScreenController> create(uiui::wayland::EventLoop &loop, LockScreenOptions options);
    ~LockScreenController() override;

    // The controls settle where the desktop goes, on the same wallpaper. `since`: they began to so many seconds ago on
    // another surface, and this one goes on for it. `veil` before: all but transparent until then.
    void arrive(double since);
    void veil(double alpha);
    // The lock may open soon: the wallpaper moves to where the way out of the lock begins
    void approach();
    // Nothing but the wallpaper from now on, as the way out of the lock begins with it. Nobody sees this happen.
    std::shared_ptr<SilkWallpaperView> becomeCurtain();
    // The controls fade away, on the screens where nobody typed. Nothing else happens.
    void leave();

    // Every key of the surface, pressed and released. Always true: nothing else may see what is typed.
    bool handleKey(const uiui::wayland::KeyInput &key);

    struct State {
        std::string date, time, message, powerHint, userName, lumenId;
        size_t dots = 0;
        bool light = false, capsLock = false, checking = false, media = false, coolingDown = false, unlocked = false;
        int failures = 0; // in a row
        int wallpapers = 0; // times the silk was painted
    };
    State state() const;
    // The controls that can be clicked, and where their centers are
    std::vector<std::pair<std::string, ipr::Point>> controls() const;

    // How long the next try has to wait after so many failures in a row
    static std::chrono::seconds cooldownAfter(int failures);

private:
    struct Impl;
    LockScreenController();
    std::unique_ptr<Impl> impl_;
};

} // namespace os_lock
