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

// The checkmark takes 0.3 s to draw. Then it is seen for as long again: it is the last thing to fade.
constexpr auto kCheckmarkHold = 420ms;

os_services::SystemControlService::Options quietOptions() {
    os_services::SystemControlService::Options options;
    options.watchIme = false;
    options.watchAudio = false;
    return options;
}

// What there is to say about the entry, one thing a line, and below it the one thing to do about it. Nothing is said
// by a color alone: whatever has one has a symbol, too.
class FeedbackView final : public uiui::View {
public:
    static constexpr size_t kLines = 3;
    static constexpr double kHeight = 116;
    struct Line {
        std::string text;
        Role role = onjeom::ink;
        const char *glyph = "";
        bool operator==(const Line &) const = default;
    };

    explicit FeedbackView(std::function<void()> retry) {
        retry_ = makeView<LensButton>(buttonStyle("arrow.clockwise", 14, 20, "얼굴로 다시 확인", type::strong, onjeom::ink), std::move(retry));
        for (auto &row : rows_) {
            row.words = makeView<Caption>(type::label, onjeom::ink, true);
            row.words->setNumberOfLines(2);
            row.mark = makeView<Glyph>("", 15, onjeom::ink, true);
        }
    }

    void assemble() {
        for (const auto &row : rows_) {
            addSubview(row.mark);
            addSubview(row.words);
        }
        addSubview(retry_);
        show({}, false);
    }

    void show(std::vector<Line> lines, bool retry) {
        lines.resize(std::min(lines.size(), kLines));
        if (shown_ && lines == lines_ && retry == retrying_) return;
        shown_ = true;
        lines_ = std::move(lines);
        retrying_ = retry;
        for (size_t index = 0; index < kLines; ++index) {
            const auto &[mark, words] = rows_[index];
            const bool used = index < lines_.size();
            mark->setHidden(!used || !*lines_[index].glyph);
            words->setHidden(!used);
            words->setText(used ? lines_[index].text : "");
            if (!used) continue;
            words->setRole(lines_[index].role);
            mark->setSymbol(lines_[index].glyph);
            mark->setRole(lines_[index].role);
        }
        if (!retry) retry_->resetFeedback();
        retry_->setHidden(!retry);
        setUserInteractionEnabled(retry);
        setNeedsLayout();
    }

    const auto &retry() const { return retry_; }
    bool isRetrying() const { return retrying_; }

protected:
    void layoutSubviews() override {
        const double w = bounds().size.width;
        double y = 0;
        for (size_t index = 0; index < lines_.size(); ++index) {
            const auto &[mark, words] = rows_[index];
            const double x = *lines_[index].glyph ? 24 : 0, height = words->heightFor(w - x);
            mark->setFrame(snapped({-1, y, 18, type::label.line}, *this));
            words->setFrame(snapped({x, y, w - x, height}, *this));
            y += height + 4;
        }
        // Its symbol stands on the axis, its area reaches past it
        const double width = retry_->sizeThatFits({w, 40}).width + 24;
        retry_->setFrame(snapped({-12, lines_.empty() ? -10 : y - 6, width, 40}, *this));
    }

private:
    struct Row {
        std::shared_ptr<Glyph> mark;
        std::shared_ptr<Caption> words;
    };
    std::shared_ptr<LensButton> retry_;
    std::array<Row, kLines> rows_;
    std::vector<Line> lines_;
    bool retrying_ = false, shown_ = false;
};

// One axis on the left. The time hangs from the top of it and the person stands at its foot; what is between them, and
// all of the middle, belongs to the wallpaper. The other side has only what is seldom needed.
class LockScreenView final : public uiui::View {
public:
    std::shared_ptr<SilkWallpaperView> wallpaper = makeView<SilkWallpaperView>();
    std::shared_ptr<ClockView> clock = makeView<ClockView>();
    std::shared_ptr<StatusPills> status = makeView<StatusPills>();
    std::shared_ptr<MediaCard> media;
    std::shared_ptr<LumenIdPill> lumenId;
    std::shared_ptr<PersonView> person;
    std::shared_ptr<PasswordField> field;
    std::shared_ptr<FeedbackView> feedback;
    std::shared_ptr<PowerBar> power;

    void assemble() {
        for (const std::shared_ptr<uiui::View> &view : std::initializer_list<std::shared_ptr<uiui::View>>{
                 wallpaper, clock, status, media, lumenId, person, field, feedback, power}) {
            addSubview(view);
        }
    }

    // A click beside them closes the power buttons
    void touchesBegan(const uiui::Touches &touches, const uiui::Event &event) override {
        power->setOpen(false);
        View::touchesBegan(touches, event);
    }

protected:
    void layoutSubviews() override {
        const auto [w, h] = bounds().size;
        if (w <= 0 || h <= 0) return;
        wallpaper->setFrame(bounds());

        constexpr double kGlyphHeight = 36, kName = 52, kField = 100, kFeedback = 168, kEntry = 212; // from the glyph's top
        constexpr double kRest = 176, kEdge = 40;
        const double axis = std::clamp(std::round(w * .069 / 4) * 4, 32., 88.);
        // On a low screen the space between them goes first, then the one below, then the one above
        const double top = std::clamp(h - 24 - kEntry - 24 - ClockView::kHeight, 24., 84.);
        const double entry = std::max(h - kRest - kEntry, top + ClockView::kHeight + 24);
        const double column = std::min(PasswordField::kWidth + 48, w - 2 * axis);

        place(*clock, {axis, top, ClockView::kWidth, ClockView::kHeight});
        place(*lumenId, {axis + kGlyphHeight / 2 - LumenIdPill::kCanvas / 2, entry + kGlyphHeight / 2 - LumenIdPill::kCanvas / 2,
                         LumenIdPill::kCanvas, LumenIdPill::kCanvas});
        place(*person, {axis, entry + kName, column, PersonView::kHeight});
        place(*field, {axis, entry + kField, std::min(PasswordField::kWidth, column), PasswordField::kHeight});
        place(*feedback, {axis, entry + kFeedback, column, FeedbackView::kHeight});

        place(*power, {w - kEdge - PowerBar::kWidth, kEdge, PowerBar::kWidth, PowerBar::kHeight});
        place(*status, {w - kEdge - PowerBar::kButton - 16 - StatusPills::kWidth, kEdge, StatusPills::kWidth, StatusPills::kHeight});
        // Never over the entry: it gives up its cover first, and then itself
        const double room = w - kEdge - (axis + column + 24), wide = std::min(MediaCard::kWidth, room);
        place(*media, {w - kEdge - wide, h - kEdge - MediaCard::kHeight, std::max(wide, 0.), MediaCard::kHeight});
        media->setFits(wide >= MediaCard::kLeast);
    }
};

} // namespace

LockServices::LockServices(uiui::wayland::EventLoop &loop) : LockServices(loop, quietOptions()) {}

LockServices::LockServices(uiui::wayland::EventLoop &loop, os_services::SystemControlService::Options options)
    : system(std::move(options)) {
    for (os_services::Service *service : std::initializer_list<os_services::Service *>{&system, &mpris}) {
        watches_.push_back(loop.watch(service->fd(), EPOLLIN, [service](uint32_t) { service->dispatch(); }));
    }
}

void LockServices::start(bool withMpris) {
    system.start();
    if (withMpris) mpris.start();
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
              showMessage(passwordOnly ? "이제 비밀번호로만 열 수 있습니다" : "비밀번호를 다시 입력하세요", onjeom::ink);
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
        view->feedback = makeView<FeedbackView>([this] { onBiometricAction(); });
        view->field = makeView<PasswordField>(eventLoop, [this] { submit(); }, [this] { onBiometricAction(); });
        view->person = makeView<PersonView>(options.userName, options.avatarPath);
        view->power = makeView<PowerBar>(eventLoop, options.onPower);
        view->assemble();
        view->wallpaper->setZoomed(!options.startsAtDesktop);
        showTime();
        connectServices();
        connectBiometric();
        updateCaption();
    }

    ~Impl() {
        for (const auto &disconnect : connections) disconnect();
        // A handler of the views may still be running, and they can outlive this
        view->field->submitButton()->setAction({});
        view->field->dismissButton()->setAction({});
        view->lumenId->button()->setAction({});
        view->feedback->retry()->setAction({});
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
        if (options.light) setLight(*options.light);
        if (!options.greeterMode) {
            if (auto *mpris = options.mpris) {
                follow(mpris->changed, [this, mpris] {
                    view->media->show(playerToShow(mpris->active()), view->window() != nullptr);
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
        updateCaption();
    }

    void updateCaption() {
        using Line = FeedbackView::Line;
        const auto phase = view->lumenId->phase();
        const bool entry = view->field->mode() == PasswordField::Mode::Entry;
        std::vector<Line> lines;
        // A pause has a line of its own
        for (size_t start = 0; start < message.size();) {
            constexpr std::string_view kBetween = " · ";
            const size_t end = message.find(kBetween, start);
            const bool first = start == 0;
            lines.push_back({message.substr(start, end == message.npos ? end : end - start), first ? messageRole : onjeom::ink,
                             first && messageRole == onjeom::danger ? "exclamationmark.circle.fill" : ""});
            start = end == message.npos ? message.size() : end + kBetween.size();
        }
        if (entry && input.capsLock()) lines.push_back({"Caps Lock이 켜져 있습니다", onjeom::wait, "exclamationmark.triangle.fill"});
        bool retry = false;
        if (message.empty() && !auth.isBusy()) {
            switch (phase) {
            case LumenIdPhase::Hidden: break;
            case LumenIdPhase::Scanning:
            case LumenIdPhase::FaceDetected: lines.push_back({"얼굴을 확인하고 있습니다", onjeom::ink, ""}); break;
            case LumenIdPhase::Matched:
                if (!biometricWaitingDismiss) lines.push_back({"얼굴을 확인했습니다", onjeom::ok, "checkmark"});
                break;
            case LumenIdPhase::NotRecognized: lines.push_back({"얼굴을 인식하지 못했습니다", onjeom::ink, ""}); [[fallthrough]];
            case LumenIdPhase::Timeout: retry = entry; break;
            }
        }
        view->feedback->show(std::move(lines), retry);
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
                     view->clock, view->status, view->media, view->person, view->field, view->feedback, view->power}) {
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
        updateCaption();
        if (!result.message.empty()) showMessage(result.message);
    }

    void setLight(bool light) {
        view->setOverrideUserInterfaceStyle(light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
    }

    void showTime() {
        const auto now = localTime(std::time(nullptr));
        view->clock->setTime(koreanDate(now), clockText(now));
    }

    void showMessage(const std::string &text, Role role = onjeom::danger) {
        message = text;
        messageRole = role;
        updateCaption();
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
        if (key.pressed && key.keysym == XKB_KEY_Escape) view->power->setOpen(false);
        updateCaption();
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
    Role messageRole = onjeom::danger;
    int failures = 0;
    bool unlocked = false;
    bool biometricWaitingDismiss = false;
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
    if (view->field->mode() == PasswordField::Mode::Entry) add("submit", view->field->submitButton());
    if (view->field->mode() == PasswordField::Mode::WaitForKey) add("dismiss", view->field->dismissButton());
    if (view->feedback->isRetrying()) add("retry", view->feedback->retry());
    if (view->lumenId->isActionable()) add("lumen-id", view->lumenId->button());
    for (const auto &[name, control] : view->media->controls()) add(name, control);
    for (const auto &[name, control] : view->power->controls()) add(name, control);
    return points;
}

} // namespace os_lock
