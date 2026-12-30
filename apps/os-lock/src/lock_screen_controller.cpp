#include "lock_screen_controller.hpp"

#include "clock_view.hpp"
#include "lumen_id_pill.hpp"
#include "media_card.hpp"
#include "minute_clock.hpp"
#include "password_field.hpp"
#include "password_input.hpp"
#include "person_view.hpp"
#include "silk_wallpaper_view.hpp"
#include "status_pills.hpp"

#include "os_services/paths.hpp"

#include <pwd.h>
#include <sys/epoll.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string_view>

namespace os_lock {
namespace {

using namespace std::chrono_literals;

// The ring has tumbled and is checked after 0.35 s. Then it is seen for as long again: it is the last thing to fade.
constexpr auto kCheckmarkHold = 680ms;

os_services::SystemControlService::Options quietOptions() {
    os_services::SystemControlService::Options options;
    options.watchIme = false;
    options.watchAudio = false;
    return options;
}

// Everything on the middle line. The date and the time hang from the top, below Lumen ID and the camera; the person and the
// way to sign in stand at the foot. All between them belongs to the wallpaper, and the corner to the machine.
class LockScreenView final : public uiui::View {
public:
    std::shared_ptr<SilkWallpaperView> wallpaper = makeView<SilkWallpaperView>();
    std::shared_ptr<ClockView> clock = makeView<ClockView>();
    std::shared_ptr<StatusPills> status = makeView<StatusPills>();
    std::shared_ptr<MediaCard> media;
    std::shared_ptr<LumenIdPill> lumenId;
    std::shared_ptr<PersonView> person;
    std::shared_ptr<PasswordField> field;
    std::shared_ptr<PowerBar> power;

    void assemble() {
        for (const std::shared_ptr<uiui::View> &view : std::initializer_list<std::shared_ptr<uiui::View>>{
                 wallpaper, clock, status, media, person, field, lumenId, power}) {
            addSubview(view);
        }
    }

    // A click beside them closes the menu, and the capsule while nothing is in it
    void touchesBegan(const uiui::Touches &touches, const uiui::Event &event) override {
        power->setOpen(false);
        if (field->shownDots() == 0) field->setOpen(false);
        if (onDismiss) onDismiss();
        View::touchesBegan(touches, event);
    }
    std::function<void()> onDismiss;

protected:
    void layoutSubviews() override {
        const auto [w, h] = bounds().size;
        if (w <= 0 || h <= 0) return;
        wallpaper->setFrame(bounds());

        constexpr double kLumenId = 62, kClock = 102;                                  // its middle, and the date's top
        constexpr double kFoot = 44, kName = 34, kAboveMedia = 24, kBelowClock = 12;
        const double middle = w / 2;
        place(*lumenId, {middle - LumenIdPill::kCanvas / 2, kLumenId - LumenIdPill::kCanvas / 2, LumenIdPill::kCanvas, LumenIdPill::kCanvas});
        place(*clock, {middle - ClockView::kWidth / 2, kClock, ClockView::kWidth, ClockView::kHeight});

        const double entry = h - kFoot - PasswordField::kCapsuleHeight;
        const double person_ = entry - kName - (PersonView::kHeight - 24);
        const double wide = std::min(PasswordField::kWidth, w - 32);
        place(*field, {middle - wide / 2, entry, wide, PasswordField::kHeight});
        place(*person, {middle - PersonView::kWidth / 2, person_, PersonView::kWidth, PersonView::kHeight});
        const double top = person_ - kAboveMedia - MediaCard::kHeight;
        place(*media, {middle - MediaCard::kWidth / 2, top, MediaCard::kWidth, MediaCard::kHeight});
        media->setFits(top >= kClock + ClockView::kHeight + kBelowClock);

        place(*power, {w - 10 - PowerBar::kWidth, 8, PowerBar::kWidth, PowerBar::kHeight});
        place(*status, {w - 10 - PowerBar::kButton - 6 - StatusPills::kWidth, 8, StatusPills::kWidth, StatusPills::kHeight});
    }
};

} // namespace

LockServices::LockServices(uiui::wayland::EventLoop &loop) : LockServices(loop, quietOptions()) {}

LockServices::LockServices(uiui::wayland::EventLoop &loop, os_services::SystemControlService::Options options)
    : system(std::move(options)), ime(loop) {
    for (os_services::Service *service : std::initializer_list<os_services::Service *>{&system, &mpris}) {
        watches_.push_back(loop.watch(service->fd(), EPOLLIN, [service](uint32_t) { service->dispatch(); }));
    }
}

void LockServices::start(bool withMpris) {
    system.start();
    if (withMpris) mpris.start();
    ime.start(ImeWatch::defaultSocket());
}

std::string discoverDefaultUser() {
    std::string bestUser;
    uid_t bestUid = std::numeric_limits<uid_t>::max();
    setpwent();
    while (const passwd *pw = getpwent()) {
        if (!pw->pw_name || !*pw->pw_name) continue;
        if (pw->pw_uid < 1000 || pw->pw_uid >= 60000) continue;
        if (!pw->pw_shell || !*pw->pw_shell) continue;
        const std::string_view shell(pw->pw_shell);
        if (shell.ends_with("nologin") || shell.ends_with("false")) continue;
        if (pw->pw_uid < bestUid) {
            bestUid = pw->pw_uid;
            bestUser = pw->pw_name;
        }
    }
    endpwent();
    return bestUser;
}

std::string resolveUserDisplayName(const std::string &user) {
    if (user.empty()) return {};
    passwd entry{};
    passwd *found = nullptr;
    std::vector<char> buffer(16384);
    if (getpwnam_r(user.c_str(), &entry, buffer.data(), buffer.size(), &found) != 0 || !found) return user;
    if (found->pw_gecos && *found->pw_gecos) {
        std::string_view gecos(found->pw_gecos);
        if (const auto comma = gecos.find(','); comma != std::string_view::npos) gecos = gecos.substr(0, comma);
        const std::string_view trimmed = os_services::trim(gecos);
        if (!trimmed.empty()) return std::string(trimmed);
    }
    return found->pw_name ? std::string(found->pw_name) : user;
}

double clockSeconds(clockid_t clock) {
    timespec time{};
    clock_gettime(clock, &time);
    return double(time.tv_sec) + double(time.tv_nsec) / 1e9;
}

struct LockScreenController::Impl {
    Impl(uiui::wayland::EventLoop &eventLoop, LockScreenOptions given)
        : options(std::move(given)), auth(eventLoop, std::move(options.auth)),
          clock(eventLoop, [this] { showTime(); noticeSleep(); }), cooldown(eventLoop, [this] {
              const bool passwordOnly = options.biometric && options.biometric->isBlocked();
              showMessage(passwordOnly ? "이제 비밀번호로만 열 수 있습니다" : "비밀번호를 다시 입력하세요");
          }),
          biometricFadeDelay(eventLoop, [this] {
              playUnlockExit(true);
          }),
          unlock(eventLoop, [this] {
              if (const auto done = options.onUnlocked) done(); // may destroy this
          }) {
        completeOptions();
        asleep = options.secondsAsleep();
        input.setCapsLock(options.capsLock ? *options.capsLock : capsLockFromLeds());

        view = std::make_shared<LockScreenView>();
        if (options.silkPrefetch) view->wallpaper->setPrefetch(std::move(options.silkPrefetch));
        auto *mpris = options.greeterMode ? nullptr : options.mpris;
        view->media = makeView<MediaCard>(MediaCard::Actions{
            .previous = [mpris] { if (mpris) mpris->previous(); },
            .playPause = [mpris] { if (mpris) mpris->playPause(); },
            .next = [mpris] { if (mpris) mpris->next(); },
        });
        view->lumenId = makeView<LumenIdPill>(eventLoop, [this] { onBiometricAction(); });
        view->field = makeView<PasswordField>(eventLoop, [this] { submit(); }, [this] { pressHint(); });
        view->person = makeView<PersonView>(options.userName, options.avatarPath, [this] { askForPassword(); });
        view->onDismiss = [this] { updateHint(); };
        view->power = makeView<PowerBar>(eventLoop, options.onPower);
        view->assemble();
        view->wallpaper->setZoomed(!options.startsAtDesktop);
        showTime();
        connectServices();
        connectBiometric();
        updateHint();
    }

    ~Impl() {
        for (const auto &disconnect : connections) disconnect();
        // A handler of the views may still be running, and they can outlive this
        view->field->submitButton()->setAction({});
        view->field->hintButton()->setAction({});
        view->person->button()->setAction({});
        view->lumenId->button()->setAction({});
        view->onDismiss = {};
    }

    void completeOptions() {
        if (!options.secondsAsleep) {
            options.secondsAsleep = [] { return clockSeconds(CLOCK_BOOTTIME) - clockSeconds(CLOCK_MONOTONIC); };
        }
        if (!options.user.empty()) {
            passwd entry{};
            passwd *found = nullptr;
            std::vector<char> buffer(16384);
            getpwnam_r(options.user.c_str(), &entry, buffer.data(), buffer.size(), &found);
            if (options.userName.empty()) options.userName = resolveUserDisplayName(options.user);
            if (options.avatarPath.empty() && found && found->pw_dir && *found->pw_dir) {
                options.avatarPath = std::string(found->pw_dir) + "/.face";
            }
        } else {
            const passwd *user = getpwuid(getuid());
            if (options.userName.empty() && user && user->pw_name) {
                options.userName = resolveUserDisplayName(user->pw_name);
            }
            if (options.avatarPath.empty()) options.avatarPath = os_services::paths::home() + "/.face";
        }
        if (options.onPower) return;
        options.onPower = [system = options.system](PowerAction action) {
            if (!system) return;
            switch (action) {
            case PowerAction::Suspend: system->suspend(); break;
            case PowerAction::Reboot: system->reboot(); break;
            case PowerAction::PowerOff: system->powerOff(); break;
            }
        };
    }

    void connectServices() {
        const auto follow = [this](os_services::Signal<> &signal, auto update) {
            const int id = signal.connect(update);
            connections.push_back([&signal, id] { signal.disconnect(id); });
            update();
        };
        if (auto *system = options.system) {
            follow(system->networkChanged, [this, system] { view->status->setNetwork(system->network()); });
            follow(system->batteryChanged, [this, system] { view->status->setBattery(system->battery()); });
            if (!options.light) {
                const int id = system->themeChanged.connect([this, system] { setLight(system->lightMode()); });
                connections.push_back([system, id] { system->themeChanged.disconnect(id); });
                setLight(options.initialLight.value_or(system->lightMode()));
            }
        }
        if (auto *ime = options.ime) follow(ime->changed, [this, ime] { view->status->setInputMode(ime->mode()); });
        if (options.light) setLight(*options.light);
        if (!options.greeterMode) {
            if (auto *mpris = options.mpris) {
                follow(mpris->changed, [this, mpris] {
                    view->media->show(playerToShow(mpris->active(), view->media->isShown()), view->window() != nullptr);
                });
            }
        }
    }

    void connectBiometric() {
        auto *bio = options.biometric;
        if (!bio) return;
        const int id = bio->subscribe([this](LumenIdPhase phase, const std::string &) {
            onBiometricPhase(phase);
        });
        connections.push_back([bio, id] { bio->unsubscribe(id); });
        onBiometricPhase(bio->phase());
        if (options.biometricAutoStart) bio->startScan();
    }

    void onBiometricPhase(LumenIdPhase phase) {
        if (unlocked) return;
        if (phase != LumenIdPhase::Matched) biometricWaitingDismiss = false;
        view->lumenId->setPhase(phase);
        if ((phase == LumenIdPhase::FaceDetected || phase == LumenIdPhase::Matched) && options.onEngaged) options.onEngaged();
        if (phase == LumenIdPhase::Matched && !auth.isBusy() && !cooldown.isActive()) {
            showMessage("");
            if (options.biometric && !options.biometric->autoDismiss()) {
                biometricWaitingDismiss = true;
                matchedAt = clockSeconds(CLOCK_BOOTTIME);
                view->lumenId->setWaitingForDismiss(true);
                view->field->setMode(PasswordField::Mode::WaitForKey);
            } else {
                view->field->setMode(PasswordField::Mode::Hidden);
                if (options.biometricPrimary) {
                    auth.authenticateBiometric([this](const AuthResult &result) { finishBiometric(result, false); });
                }
            }
        } else if (phase != LumenIdPhase::Matched) {
            view->field->setMode(PasswordField::Mode::Entry);
        }
        updateHint();
    }

    // One line for all there is to say. Nothing that went wrong: how to sign in.
    void updateHint() {
        const auto phase = view->lumenId->phase();
        const auto mode = view->field->mode();
        const bool open = view->field->isOpen();
        std::string text = message;
        if (mode == PasswordField::Mode::Entry && input.capsLock()) {
            text += (text.empty() ? "" : " · ") + std::string("Caps Lock이 켜져 있습니다");
        }
        retrying = false;
        if (mode == PasswordField::Mode::WaitForKey) {
            text = "계속하려면 아무 키나 누르세요";
        } else if (text.empty() && mode == PasswordField::Mode::Entry && !auth.isBusy()) {
            retrying = view->lumenId->isRetryable() && !options.biometric->isBlocked();
            if (phase == LumenIdPhase::NotRecognized) text = "얼굴을 인식하지 못했습니다 · 다시 시도";
            else if (retrying) text = open ? "Lumen ID 다시 시도" : "비밀번호 입력 또는 Lumen ID 다시 시도";
            else if (open) text = "";
            else if (phase == LumenIdPhase::Hidden) text = "비밀번호 입력";
            else text = "Lumen ID 또는 비밀번호 입력";
        }
        // Below the capsule there is nothing left to press but another try
        view->field->setHint(text, mode == PasswordField::Mode::WaitForKey || (mode == PasswordField::Mode::Entry && (retrying || !open)));
    }

    void pressHint() {
        if (biometricWaitingDismiss || retrying) onBiometricAction();
        else askForPassword();
    }

    void askForPassword() {
        if (unlocked) return;
        if (biometricWaitingDismiss) return onBiometricAction();
        view->power->setOpen(false);
        view->field->setOpen(true);
        updateHint();
    }

    void onBiometricAction() {
        noticeSleep();
        if (biometricWaitingDismiss) {
            dismissBiometric();
            return;
        }
        retryBiometric();
    }

    void dismissBiometric() {
        if (!biometricWaitingDismiss || unlocked || auth.isBusy() || cooldown.isActive() || options.biometric->isBlocked()) return;
        if (clockSeconds(CLOCK_BOOTTIME) - matchedAt > std::chrono::duration<double>(options.biometricMatchLifetime).count()) {
            retryBiometric();
            return;
        }
        biometricWaitingDismiss = false;
        view->lumenId->setWaitingForDismiss(false);
        showMessage("");
        auth.authenticateBiometric([this](const AuthResult &result) { finishBiometric(result, true); });
    }

    // The clock reports when the machine wakes up, and a key may be even earlier. Whoever is there now is looked at.
    void noticeSleep() {
        const double slept = options.secondsAsleep();
        if (slept < asleep + 0.5) return;
        asleep = slept;
        if (!options.biometric) return;
        const auto phase = options.biometric->phase();
        if (phase != LumenIdPhase::Scanning && phase != LumenIdPhase::FaceDetected) retryBiometric();
    }

    void retryBiometric() {
        if (unlocked || auth.isBusy() || cooldown.isActive() || !options.biometric || options.biometric->isBlocked()) return;
        biometricWaitingDismiss = false;
        showMessage("");
        options.biometric->startScan();
    }

    // Only what the desktop does not have goes. The wallpaper stays where it is, for whoever takes over from here.
    void fadeControls(bool dissolveLumenId) {
        const double duration = std::chrono::duration<double>(options.leaveDuration).count();
        view->power->setOpen(false);
        const uiui::AnimationOptions fromHere(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
        uiui::View::animate(duration, 0, fromHere, [this] {
            for (const std::shared_ptr<uiui::View> &control : std::initializer_list<std::shared_ptr<uiui::View>>{
                     view->clock, view->status, view->media, view->person, view->field, view->power}) {
                control->setAlpha(0);
            }
        });
        if (dissolveLumenId) {
            view->lumenId->dissolve(duration);
        } else {
            fade(view->lumenId, 0, duration);
        }
    }

    void playUnlockExit(bool dissolveLumenId) {
        fadeControls(dissolveLumenId);
        // Not the end of the animation: a surface that is not visible gets no frames.
        unlock.start(options.leaveDuration);
        if (options.onLeaving) options.onLeaving();
    }

    void finishBiometric(const AuthResult &result, bool immediateFade) {
        if (result.ok()) {
            unlocked = true;
            biometricWaitingDismiss = false;
            if (options.biometric) options.biometric->cancel();
            if (immediateFade) {
                playUnlockExit(true);
            } else {
                biometricFadeDelay.start(kCheckmarkHold);
            }
            return;
        }
        biometricWaitingDismiss = false;
        view->lumenId->setWaitingForDismiss(false);
        view->field->setMode(PasswordField::Mode::Entry);
        view->lumenId->setPhase(LumenIdPhase::Timeout);
        updateHint();
        if (!result.message.empty()) showMessage(result.message);
    }

    void setLight(bool light) {
        view->setOverrideUserInterfaceStyle(light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
    }

    void showTime() {
        const auto now = localTime(std::time(nullptr));
        view->clock->setTime(koreanDate(now), clockText(now));
    }

    void showMessage(const std::string &text) {
        message = text;
        updateHint();
    }

    static bool isModifierKey(uint32_t keysym) {
        switch (keysym) {
        case XKB_KEY_Shift_L:
        case XKB_KEY_Shift_R:
        case XKB_KEY_Control_L:
        case XKB_KEY_Control_R:
        case XKB_KEY_Alt_L:
        case XKB_KEY_Alt_R:
        case XKB_KEY_Super_L:
        case XKB_KEY_Super_R:
        case XKB_KEY_Meta_L:
        case XKB_KEY_Meta_R:
        case XKB_KEY_Caps_Lock:
        case XKB_KEY_Num_Lock:
            return true;
        default: return false;
        }
    }

    void handleKey(const uiui::wayland::KeyInput &key) {
        if (unlocked) return;
        const bool waited = biometricWaitingDismiss;
        noticeSleep();
        if (waited) {
            input.track(key);
            if (key.pressed && !isModifierKey(key.keysym)) dismissBiometric();
            return;
        }
        if (auth.isBusy()) {
            input.track(key);
        } else if (input.handle(key) == PasswordInput::Effect::Submit) {
            submit();
        } else {
            view->field->setCharacters(input.secret().characters());
            if (!input.secret().empty()) view->power->setOpen(false);
            if (!input.secret().empty() && options.onEngaged) options.onEngaged();
        }
        if (key.pressed && !isModifierKey(key.keysym)) {
            if (key.keysym != XKB_KEY_Escape) view->field->setOpen(true);
            else if (view->power->isOpen()) view->power->setOpen(false);
            else if (!auth.isBusy()) view->field->setOpen(false);
        }
        updateHint();
    }

    void submit() {
        if (unlocked || auth.isBusy() || input.secret().empty()) return;
        if (cooldown.isActive()) {
            return; // what was typed stays, and so does what is said about the pause
        }
        if (options.biometric) options.biometric->cancel();
        auth.authenticate(input.take(), [this](const AuthResult &result) { finish(result); });
        view->field->setCharacters(0);
        view->field->setChecking(true);
        showMessage("");
    }

    void finish(const AuthResult &result) {
        view->field->setChecking(false);
        if (result.ok()) {
            unlocked = true;
            if (options.biometric) options.biometric->cancel();
            playUnlockExit(false);
            return;
        }
        if (result.outcome == AuthResult::Outcome::Unavailable) {
            showMessage("비밀번호를 확인할 수 없습니다" + (result.message.empty() ? "" : " · " + result.message));
            return;
        }
        ++failures;
        if (options.biometric) options.biometric->passwordFailed();
        std::string text = result.message.empty() ? "비밀번호가 올바르지 않습니다" : result.message;
        if (const auto wait = cooldownAfter(failures); wait > 0s) {
            text += " · " + std::to_string(wait.count()) + "초 후 다시 시도하세요";
            cooldown.start(wait);
        }
        showMessage(text);
    }

    LockScreenOptions options;
    PasswordInput input;
    PamAuthenticator auth;
    std::shared_ptr<LockScreenView> view;
    MinuteClock clock;
    uiui::wayland::Timer cooldown, biometricFadeDelay, unlock;
    std::vector<std::function<void()>> connections;
    std::string message;
    int failures = 0;
    bool unlocked = false;
    bool biometricWaitingDismiss = false;
    bool retrying = false; // what the hint offers
    double matchedAt = 0, asleep = 0;
};

LockScreenController::LockScreenController() = default;
LockScreenController::~LockScreenController() = default;

std::shared_ptr<LockScreenController>
LockScreenController::create(uiui::wayland::EventLoop &loop, LockScreenOptions options) {
    std::shared_ptr<LockScreenController> controller(new LockScreenController());
    controller->impl_ = std::make_unique<Impl>(loop, std::move(options));
    controller->setView(controller->impl_->view);
    return controller;
}

void LockScreenController::enter() {
    impl_->view->wallpaper->zoomIn();
}

void LockScreenController::leave() {
    if (!impl_->unlocked) impl_->fadeControls(true);
}

bool LockScreenController::handleKey(const uiui::wayland::KeyInput &key) {
    impl_->handleKey(key);
    return true;
}

std::chrono::seconds LockScreenController::cooldownAfter(int failures) {
    return failures < 3 ? 0s : failures == 3 ? 5s : failures == 4 ? 10s : 30s;
}

LockScreenController::State LockScreenController::state() const {
    const auto &view = *impl_->view;
    return {
        .date = view.clock->date(),
        .time = view.clock->time(),
        .message = impl_->message,
        .powerHint = view.power->hint(),
        .userName = impl_->options.userName,
        .lumenId = lumenIdPhaseName(view.lumenId->phase()),
        .dots = view.field->shownDots(),
        .light = view.traitCollection().userInterfaceStyle != uiui::UserInterfaceStyle::Dark,
        .capsLock = impl_->input.capsLock(),
        .checking = impl_->auth.isBusy(),
        .media = view.media->isShown(),
        .coolingDown = impl_->cooldown.isActive(),
        .unlocked = impl_->unlocked,
        .failures = impl_->failures,
        .wallpapers = view.wallpaper->rasterizations(),
    };
}

std::vector<std::pair<std::string, ipr::Point>> LockScreenController::controls() const {
    const auto &view = impl_->view;
    view->layoutIfNeeded();
    std::vector<std::pair<std::string, ipr::Point>> points;
    const auto add = [&](const char *name, const std::shared_ptr<uiui::View> &control) {
        const auto size = control->bounds().size;
        if (const auto point = control->convertPointToView({size.width / 2, size.height / 2}, view)) points.emplace_back(name, *point);
    };
    const bool entry = view->field->mode() == PasswordField::Mode::Entry;
    if (entry) add("person", view->person->button());
    if (view->field->isOpen()) add("submit", view->field->submitButton());
    if (view->field->mode() == PasswordField::Mode::WaitForKey) add("dismiss", view->field->hintButton());
    else if (impl_->retrying) add("retry", view->field->hintButton());
    else if (entry && !view->field->isOpen()) add("hint", view->field->hintButton());
    if (view->lumenId->isActionable()) add("lumen-id", view->lumenId->button());
    for (const auto &[name, control] : view->media->controls()) add(name, control);
    for (const auto &[name, control] : view->power->controls()) add(name, control);
    return points;
}

} // namespace os_lock
