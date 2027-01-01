#include "lock_screen_controller.hpp"

#include "clock_view.hpp"
#include "lumen_id_pill.hpp"
#include "media_card.hpp"
#include "minute_clock.hpp"
#include "password_field.hpp"
#include "password_input.hpp"
#include "silk_wallpaper_view.hpp"
#include "status_pills.hpp"

#include "os_services/paths.hpp"

#include <pwd.h>
#include <sys/epoll.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <numbers>
#include <string_view>
#include <utility>

namespace os_lock {
namespace {

using namespace std::chrono_literals;

constexpr double kAvatar = 52;
constexpr double kJewelTop = 14;
// The checkmark is drawn after 0.35 s. Then it is seen for a while, and glides back up into the camera's edge: sooner when the
// lock opens by itself.
constexpr auto kCheckmarkHold = 560ms, kCheckmarkHoldWaiting = 850ms;
constexpr auto kLongestExpectation = 2500ms; // the daemon may have to start first

os_services::SystemControlService::Options quietOptions() {
    os_services::SystemControlService::Options options;
    options.watchIme = false;
    options.watchAudio = false;
    return options;
}

class ProfileView final : public uiui::View {
public:
    static constexpr double kWidth = 260, kHeight = kAvatar + 8 + 20;

    ProfileView(const std::string &name, const std::string &picture) {
        setUserInteractionEnabled(false);
        std::error_code error;
        if (std::filesystem::is_regular_file(picture, error)) photo_ = uiui::Image::fromFile(picture);
        if (photo_) {
            face_ = std::make_shared<uiui::ImageView>();
        } else {
            icon_ = makeView<SymbolView>("person.fill", 25, ShellPalette::primary);
            ring_ = makeGlass(kAvatar / 2);
            ring_->contentView()->addSubview(icon_);
        }
        name_ = makeWallpaperLabel(15, uiui::FontWeight::Semibold, ShellPalette::primary);
        name_->setText(name);
    }
    void assemble() {
        face_ ? addSubview(face_) : addSubview(ring_);
        addSubview(name_);
    }
    // The name lies on the wallpaper, and only a circle without a photo is glass
    std::shared_ptr<uiui::View> glass() const { return ring_; }

protected:
    void layoutSubviews() override {
        const auto circle = snapped({(kWidth - kAvatar) / 2, 0, kAvatar, kAvatar}, *this);
        if (face_) {
            face_->setFrame(circle);
            const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
            if (scale != std::exchange(drawnScale_, scale)) face_->setImage(roundPhoto(photo_, kAvatar, scale));
        } else {
            ring_->setFrame(circle);
            icon_->setBox({0, 0, kAvatar, kAvatar});
        }
        name_->setFrame(snapped({0, kAvatar + 8, kWidth, 20}, *this));
    }

private:
    // The photo is all of the circle. Without one it is glass, with a figure on it.
    std::shared_ptr<const uiui::Image> photo_;
    std::shared_ptr<uiui::ImageView> face_;
    double drawnScale_ = 0;
    std::shared_ptr<uiui::VisualEffectView> ring_;
    std::shared_ptr<SymbolView> icon_;
    std::shared_ptr<uiui::Label> name_;
};

// The quiet line below the password field. When Lumen ID can try again, a click on it does, too.
class CaptionView final : public uiui::View {
public:
    static constexpr double kWidth = 520, kHeight = 22;

    explicit CaptionView(std::function<void()> onClick) {
        button_ = PressableView::create(kHeight / 2);
        button_->onPrimary = std::move(onClick);
        button_->onHover = [this](bool hovered) { label_->setTextColor(hovered ? ShellPalette::primary : ShellPalette::secondary); };
        label_ = makeWallpaperLabel(12.5, uiui::FontWeight::Semibold, ShellPalette::secondary);
        label_->setUserInteractionEnabled(false);
        button_->addSubview(label_);
    }
    void assemble() {
        addSubview(button_);
        setAlpha(0);
        setUserInteractionEnabled(false);
    }
    const std::shared_ptr<PressableView> &button() const { return button_; }

    // Empty: it fades out with its words
    void show(const std::string &text, bool clickable) {
        setUserInteractionEnabled(clickable && !text.empty());
        if (!isUserInteractionEnabled()) {
            button_->resetInteraction();
            label_->setTextColor(ShellPalette::secondary);
        }
        if (!text.empty() && text != label_->text()) {
            const bool replaces = alpha() > 0 && window();
            label_->setText(text);
            setNeedsLayout();
            if (replaces) uiui::View::performWithoutAnimation([this] { setAlpha(0); });
        }
        fade(std::static_pointer_cast<uiui::View>(shared_from_this()), text.empty() ? 0 : 1, 0.25);
    }

protected:
    void layoutSubviews() override {
        const double width = std::min(kWidth, std::ceil(label_->intrinsicContentSize().width) + 24);
        button_->setFrame(snapped({(kWidth - width) / 2, 0, width, kHeight}, *this));
        label_->setFrame({0, 0, button_->bounds().size.width, kHeight});
    }

private:
    std::shared_ptr<PressableView> button_;
    std::shared_ptr<uiui::Label> label_;
};

// Clean, glass-free unlocked prompt shown in place of the password field when waiting for a key or click.
class DismissPill final : public uiui::View {
public:
    static constexpr double kWidth = 248, kHeight = 36;

    explicit DismissPill(std::function<void()> onDismiss) {
        button_ = PressableView::create(kHeight / 2);
        button_->onPrimary = std::move(onDismiss);
        using uiui::Color;
        button_->setFill({
            .rest = Color::clear(),
            .hovered = ShellPalette::faint,
            .pressed = ShellPalette::pressed,
        });
        icon_ = makeView<SymbolView>("lock.open.fill", 13.5, ShellPalette::secondary, uiui::ImageSymbolWeight::Medium);
        label_ = makeWallpaperLabel(13.5, uiui::FontWeight::Medium, ShellPalette::primary);
        label_->setText("아무 키나 눌러 시작");
        button_->addSubview(icon_);
        button_->addSubview(label_);
    }

    void assemble() {
        addSubview(button_);
        setAlpha(0);
        setUserInteractionEnabled(false);
    }

    void setShown(bool shown) {
        if (shown == shown_) return;
        shown_ = shown;
        setUserInteractionEnabled(shown);
        if (shown) {
            uiui::View::performWithoutAnimation([this] { setTransform(ipr::Transform3D::translation(0, 6)); });
        }
        const uiui::AnimationOptions opts(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
        uiui::View::animate(0.28, 0, opts, [this, shown] {
            setAlpha(shown ? 1.0 : 0.0);
            setTransform(shown ? ipr::Transform3D() : ipr::Transform3D::translation(0, 6));
        });
    }

    const std::shared_ptr<PressableView> &button() const { return button_; }

protected:
    void layoutSubviews() override {
        button_->setFrame({0, 0, kWidth, kHeight});
        const double textW = std::ceil(label_->intrinsicContentSize().width) + 2;
        const double iconW = 16, gap = 7;
        const double totalW = iconW + gap + textW;
        const double x = (kWidth - totalW) / 2;
        icon_->setBox(snapped({x, 0, iconW, kHeight}, *this));
        label_->setFrame(snapped({x + iconW + gap, 0, textW, kHeight}, *this));
    }

private:
    std::shared_ptr<PressableView> button_;
    std::shared_ptr<SymbolView> icon_;
    std::shared_ptr<uiui::Label> label_;
    bool shown_ = false;
};

class LockScreenView final : public uiui::View {
public:
    std::shared_ptr<SilkWallpaperView> wallpaper = makeView<SilkWallpaperView>();
    std::shared_ptr<ClockView> clock = makeView<ClockView>();
    std::shared_ptr<StatusPills> status = makeView<StatusPills>();
    std::shared_ptr<MediaCard> media;
    std::shared_ptr<ProfileView> profile;
    std::shared_ptr<LumenIdPill> lumenId;
    std::shared_ptr<PasswordField> field;
    std::shared_ptr<DismissPill> dismissPill;
    std::shared_ptr<uiui::Label> message;
    std::shared_ptr<CaptionView> caption;
    std::shared_ptr<PowerMenu> power;
    bool expectsLumenId = false; // it is not there yet

    bool hasRoomForLumenId() const { return expectsLumenId || lumenId->isVisible(); }

    void assemble() {
        message = makeWallpaperLabel(12.5, uiui::FontWeight::Semibold, uiui::Color(1, 0.84f, 0.82f));
        message->setAlpha(0);
        addSubview(wallpaper);
        for (const auto &view : overlays()) {
            // What lies straight on the wallpaper is white, in the light and the dark. What lies on glass follows that: setLightGlass.
            view->setOverrideUserInterfaceStyle(uiui::UserInterfaceStyle::Dark);
            addSubview(view);
        }
        const auto hover = std::make_shared<HoverRecognizer>();
        hover->addTarget(std::static_pointer_cast<LockScreenView>(shared_from_this()), &LockScreenView::pointerDidMove);
        addGestureRecognizer(hover);
    }

    void pointerDidMove(uiui::HoverGestureRecognizer &recognizer) {
        if (recognizer.state() != uiui::GestureState::Began && recognizer.state() != uiui::GestureState::Changed) return;
        if (const auto at = recognizer.locationInView(clock)) clock->setPointer(*at);
    }

    // As the desktop's glass would be over this wallpaper, and all of it alike. The digits of the clock are always light.
    void setLightGlass(bool light) {
        if (lightGlass == light) return;
        lightGlass = light;
        const auto style = light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark;
        uiui::View::performWithoutAnimation([&] {
            for (const auto &view : std::initializer_list<std::shared_ptr<uiui::View>>{status, media, profile->glass(), field, power}) {
                if (view) view->setOverrideUserInterfaceStyle(style);
            }
        });
    }
    std::optional<bool> lightGlass;

    // Everything the desktop does not have
    std::vector<std::shared_ptr<uiui::View>> overlays() const {
        return {clock, status, media, profile, lumenId, field, dismissPill, message, caption, power};
    }

protected:
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout(); // the silk may be another one
    }

    void layoutSubviews() override {
        const auto size = bounds().size;
        // Not their frames: the controls may be on their way in or out
        const auto place = [&](uiui::View &view, const ipr::Rect &wanted) {
            const auto box = snapped(wanted, *this);
            view.setBounds({0, 0, box.size.width, box.size.height});
            view.setCenter({box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2});
        };
        const auto centered = [&](uiui::View &view, double y, double width, double height) {
            place(view, {(size.width - width) / 2, y, width, height});
        };
        place(*wallpaper, {0, 0, size.width, size.height});
        place(*status, {size.width - 18 - 320, 16, 320, StatusPills::kHeight});

        // Under the camera. Not its frame: it may be shaking.
        constexpr double kCanvas = LumenIdPill::kCanvas;
        lumenId->setBounds({0, 0, kCanvas, kCanvas});
        const auto jewel = snapped({(size.width - kCanvas) / 2, kJewelTop - (kCanvas - LumenIdPill::kEdge) / 2, kCanvas, kCanvas}, *this);
        lumenId->setCenter({jewel.origin.x + kCanvas / 2, jewel.origin.y + kCanvas / 2});

        const double clockTop = hasRoomForLumenId() ? std::clamp(size.height * 0.129, 100.0, 126.0)
                                                     : std::clamp(size.height * 0.088, 48.0, 110.0);
        centered(*clock, clockTop, std::min(size.width, 640.0), ClockView::kHeight);

        place(*power, {size.width - 18 - PowerMenu::kButton, size.height - 16 - PowerMenu::kButton, PowerMenu::kButton, PowerMenu::kButton});
        double y = size.height - 110;
        centered(*message, y, 520, 18);
        centered(*caption, y - 2, CaptionView::kWidth, CaptionView::kHeight);
        y -= 10 + PasswordField::kHeight;
        // Not its frame: it may be shaking
        field->setBounds({0, 0, PasswordField::kWidth, PasswordField::kHeight});
        const auto box = snapped({(size.width - PasswordField::kWidth) / 2, y, PasswordField::kWidth, PasswordField::kHeight}, *this);
        field->setCenter({box.origin.x + PasswordField::kWidth / 2, box.origin.y + PasswordField::kHeight / 2});
        // DismissPill sits in the exact slot vacated by the password field once Lumen ID verifies the user
        dismissPill->setBounds({0, 0, DismissPill::kWidth, DismissPill::kHeight});
        const auto dBox = snapped({(size.width - DismissPill::kWidth) / 2, y + (PasswordField::kHeight - DismissPill::kHeight) / 2,
                                   DismissPill::kWidth, DismissPill::kHeight}, *this);
        dismissPill->setCenter({dBox.origin.x + DismissPill::kWidth / 2, dBox.origin.y + DismissPill::kHeight / 2});
        y -= 14 + ProfileView::kHeight;
        centered(*profile, y, ProfileView::kWidth, ProfileView::kHeight);
        y -= 22 + MediaCard::kHeight;
        centered(*media, y, MediaCard::kWidth, MediaCard::kHeight);

        // The wallpaper may still be painted, and only then it is known how bright it is. The rest goes ahead meanwhile.
        for (const auto &view : overlays()) view->layoutIfNeeded();
        wallpaper->layoutIfNeeded();
        if (const auto light = wallpaper->wantsLightGlass()) setLightGlass(*light);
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
              showMessage(passwordOnly ? "이제 비밀번호로만 열 수 있습니다" : "비밀번호를 다시 입력하세요");
          }),
          biometricRetractDelay(eventLoop, [this] {
              view->lumenId->retract();
              if (!unlocked) return moveClock();
              // Its last bit goes with everything else
              const auto way = std::chrono::milliseconds(int(LumenIdPill::kRetract * 1000));
              biometricFadeDelay.start(std::max(1ms, way - options.leaveDuration));
          }),
          biometricFadeDelay(eventLoop, [this] {
              playUnlockExit();
          }),
          expectation(eventLoop, [this] { showPhase(options.biometric->phase()); }),
          unlock(eventLoop, [this] {
              if (const auto done = options.onUnlocked) done(); // may destroy this
          }) {
        completeOptions();
        asleep = options.secondsAsleep();
        input.setCapsLock(options.capsLock ? *options.capsLock : capsLockFromLeds());

        view = std::make_shared<LockScreenView>();
        view->wallpaper->setShade(options.silkShade);
        if (options.silkPrefetch) view->wallpaper->setPrefetch(std::move(options.silkPrefetch));
        auto *mpris = options.greeterMode ? nullptr : options.mpris;
        view->media = makeView<MediaCard>(MediaCard::Actions{
            .previous = [mpris] { if (mpris) mpris->previous(); },
            .playPause = [mpris] { if (mpris) mpris->playPause(); },
            .next = [mpris] { if (mpris) mpris->next(); },
        });
        view->profile = makeView<ProfileView>(options.userName, options.avatarPath);
        view->lumenId = makeView<LumenIdPill>(eventLoop, [this] { onBiometricAction(); });
        view->caption = makeView<CaptionView>([this] { onBiometricAction(); });
        view->field = makeView<PasswordField>([this] { submit(); });
        view->dismissPill = makeView<DismissPill>([this] { dismissBiometric(); });
        view->power = makeView<PowerMenu>(options.onPower);
        view->assemble();
        view->status->setCapsLock(input.capsLock());
        showTime();
        connectServices();
        connectBiometric();
        view->expectsLumenId = options.biometricSoon; // the cover as well, which has no biometric
    }

    ~Impl() {
        for (const auto &disconnect : connections) disconnect();
        // A handler of the views may still be running, and they can outlive this
        view->field->submitButton()->onPrimary = {};
        view->dismissPill->button()->onPrimary = {};
        view->lumenId->button()->onPrimary = {};
        view->caption->button()->onPrimary = {};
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
        if (options.biometricSoon) expectation.start(kLongestExpectation);
        if (options.biometricAutoStart) bio->startScan();
    }

    // The clock makes room for Lumen ID, and takes it back
    void moveClock() {
        view->setNeedsLayout();
        if (!view->window()) return;
        const uiui::AnimationOptions fromHere(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
        uiui::View::animateSpring(0.52, 0.12, 0, 0, fromHere, [this] { view->layoutIfNeeded(); });
    }

    void showPhase(LumenIdPhase phase) {
        const bool hadRoom = view->hasRoomForLumenId();
        view->expectsLumenId = false;
        expectation.stop();
        view->lumenId->setPhase(phase);
        if (hadRoom != view->hasRoomForLumenId()) moveClock();
    }

    void onBiometricPhase(LumenIdPhase phase) {
        if (unlocked) return;
        biometricRetractDelay.stop();
        if (phase != LumenIdPhase::Matched) biometricWaitingDismiss = false;
        showPhase(phase);
        if ((phase == LumenIdPhase::FaceDetected || phase == LumenIdPhase::Matched) && options.onEngaged) options.onEngaged();
        if (phase == LumenIdPhase::Matched && !auth.isBusy() && !cooldown.isActive()) {
            showMessage("");
            hidePasswordField(true);
            if (options.biometric && !options.biometric->autoDismiss()) {
                biometricWaitingDismiss = true;
                matchedAt = clockSeconds(CLOCK_BOOTTIME);
                view->lumenId->setWaitingForDismiss(true);
                view->dismissPill->setShown(true);
                biometricRetractDelay.start(kCheckmarkHoldWaiting);
            } else if (options.biometricPrimary) {
                auth.authenticateBiometric([this](const AuthResult &result) { finishBiometric(result, false); });
            }
        } else if (phase != LumenIdPhase::Matched) {
            view->dismissPill->setShown(false);
            hidePasswordField(false);
        }
        updateCaption();
    }

    void hidePasswordField(bool hidden) {
        if (hidden == passwordFieldHidden) return;
        passwordFieldHidden = hidden;
        view->field->setUserInteractionEnabled(!hidden);
        const uiui::AnimationOptions opts(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
        uiui::View::animate(0.22, 0, opts, [this, hidden] {
            view->field->setAlpha(hidden ? 0.0 : 1.0);
            view->field->setTransform(hidden ? ipr::Transform3D::scale(0.92, 0.92) : ipr::Transform3D());
        });
    }

    // An error takes its place
    void updateCaption() {
        view->caption->show(message.empty() ? view->lumenId->caption() : std::string{}, view->lumenId->isActionable());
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

    static ipr::Transform3D liftTransform(double dy, double scale) {
        auto t = ipr::Transform3D::scale(scale, scale);
        t.m42 = dy;
        return t;
    }

    // All that can be seen. Not by the alpha of all of it together: glass sees nothing in a group.
    void veil(double alpha) {
        auto all = view->overlays();
        all.push_back(view->wallpaper);
        uiui::View::performWithoutAnimation([&] {
            for (const auto &v : all) {
                if (v->alpha() <= 0) continue;
                veiled.push_back({v, v->alpha()});
                v->setAlpha(alpha);
            }
        });
    }

    // The wallpaper stays where the desktop has it, and covers what else is there. On it the controls settle from a little in
    // front of the display, while the windows sink back behind it: one movement into the depth, the same way for all, and
    // the one fades into the other. The spring is that of the way out of the lock (kUnlock... in taskbar_panel.cpp,
    // reveal.hpp of liquid-glass-engine), only slower: soon at speed and then slower all the way, without a bounce, the
    // outermost first and what is near the middle last. After `since` seconds of it, when none of them fades any more,
    // another surface takes over in the middle of the movement.
    void arrive(double since) {
        constexpr double kFrom = 1.22, kSettle = .38, kPush = .35, kWait = .02, kSweep = .03, kFade = .11;
        // What is of glass shows the wallpaper of the cover, but not the desktop behind that: black, for as long as the wallpaper
        // lets it through. So it comes along with it.
        constexpr double kGlassWait = .105, kGlass = .1;
        constexpr double kCoverWait = .075, kCover = .13, pace = 2 * std::numbers::pi / kSettle;
        view->layoutIfNeeded();
        const double halfWidth = view->bounds().size.width / 2, halfHeight = view->bounds().size.height / 2;
        const auto delay = [&](const uiui::View &v) {
            const double out = std::max(std::abs(v.center().x / halfWidth - 1), std::abs(v.center().y / halfHeight - 1));
            return kWait + kSweep * (1 - std::min(out, 1.));
        };
        view->clock->setMoving(true);
        for (const auto &v : view->overlays()) {
            // These two have a way in of their own, and begin it elsewhere
            if ((v == view->lumenId || v == view->dismissPill) && v->alpha() <= 0) continue;
            const double late = delay(*v), way = pace * std::max(0., since - late), rest = 1 + (1 - kPush) * way;
            const double scale = 1 + (kFrom - 1) * rest * std::exp(-way);
            uiui::View::performWithoutAnimation([&] {
                auto near = ipr::Transform3D::scale(scale, scale);
                near.m41 = (scale - 1) * (v->center().x - halfWidth);
                near.m42 = (scale - 1) * (v->center().y - halfHeight);
                v->setTransform(near);
            });
            uiui::View::animateSpring(kSettle, 0, pace * (kPush + (1 - kPush) * way) / rest, std::max(0., late - since), {},
                                      [&] { v->setTransform(ipr::Transform3D::identity); },
                                      v == view->clock ? [clock = std::weak_ptr(view->clock)](bool) {
                                          if (const auto still = clock.lock()) still->setMoving(false);
                                      } : uiui::ViewAnimation::Completion{});
        }
        for (const auto &[v, alpha] : std::exchange(veiled, {})) {
            const bool wall = v == view->wallpaper;
            const bool glass = v == view->clock || v == view->status || v == view->media || v == view->profile || v == view->field || v == view->power;
            const double wait = wall ? kCoverWait : glass ? kGlassWait : delay(*v);
            uiui::View::animate(wall ? kCover : glass ? kGlass : kFade, wait,
                                uiui::AnimationOptions(wall || glass ? uiui::AnimationCurve::EaseInOut : uiui::AnimationCurve::EaseOut),
                                [&] { v->setAlpha(alpha); });
        }
    }

    std::shared_ptr<SilkWallpaperView> becomeCurtain() {
        for (const auto &disconnect : std::exchange(connections, {})) disconnect();
        veiled.clear();
        uiui::View::performWithoutAnimation([this] {
            for (const auto &v : view->overlays()) v->removeFromSuperview();
        });
        // Not just set: it may still be on its way there, if the screen went off
        uiui::View::animate(0, 0, {}, [this] { view->wallpaper->setAlpha(1); });
        return view->wallpaper;
    }

    // Only what the desktop does not have goes. The wallpaper stays where it is, for whoever takes over from here.
    void fadeControls() {
        view->power->setOpen(false);
        const double duration = std::chrono::duration<double>(options.leaveDuration).count();
        const uiui::AnimationOptions liftOpts(uiui::AnimationCurve::EaseInOut, 1, false, false, false, true);
        uiui::View::animate(duration, 0, liftOpts, [this] {
            view->clock->setAlpha(0);
            view->clock->setTransform(liftTransform(-22, 1.03));
            view->status->setAlpha(0);
            view->status->setTransform(liftTransform(-10, 1.0));
            const auto lower = liftTransform(-14, 0.97);
            for (const std::shared_ptr<uiui::View> &v : std::initializer_list<std::shared_ptr<uiui::View>>{
                     view->media, view->profile, view->field, view->dismissPill, view->caption, view->message, view->power}) {
                v->setAlpha(0);
                v->setTransform(lower);
            }
        });
        view->lumenId->retract(duration);
    }

    void playUnlockExit() {
        biometricRetractDelay.stop();
        fadeControls();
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
                playUnlockExit();
            } else {
                biometricRetractDelay.start(kCheckmarkHold);
            }
            return;
        }
        biometricWaitingDismiss = false;
        view->lumenId->setWaitingForDismiss(false);
        view->dismissPill->setShown(false);
        hidePasswordField(false);
        biometricRetractDelay.stop();
        showPhase(LumenIdPhase::Timeout);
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

    void showMessage(const std::string &text) {
        if (!text.empty()) view->message->setText(text); // an old one fades out with its words
        message = text;
        fade(view->message, text.empty() ? 0 : 1, 0.2);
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
        if (key.pressed && !isModifierKey(key.keysym) && view->power->isOpen()) {
            view->power->setOpen(false);
            // It closes the menu, and nothing else
            if (key.keysym == XKB_KEY_Escape) return;
        }
        const bool waited = biometricWaitingDismiss;
        noticeSleep();
        if (waited) {
            input.track(key);
            view->status->setCapsLock(input.capsLock());
            if (key.pressed && !isModifierKey(key.keysym)) dismissBiometric();
            return;
        }
        if (auth.isBusy()) {
            input.track(key);
        } else if (input.handle(key) == PasswordInput::Effect::Submit) {
            submit();
        } else {
            view->field->setCharacters(input.secret().characters());
            if (!input.secret().empty() && options.onEngaged) options.onEngaged();
        }
        view->status->setCapsLock(input.capsLock());
    }

    void submit() {
        if (unlocked || auth.isBusy() || input.secret().empty()) return;
        if (cooldown.isActive()) {
            // What was typed stays
            fade(view->message, 0.35, 0);
            fade(view->message, 1, 0.3);
            return;
        }
        if (options.biometric) options.biometric->cancel();
        auth.authenticate(input.take(), [this](const AuthResult &result) { finish(result); });
        view->field->setCharacters(0);
        view->field->setChecking(true);
        showMessage("");
    }

    void finish(const AuthResult &result) {
        if (result.ok()) {
            unlocked = true;
            if (options.biometric) options.biometric->cancel();
            playUnlockExit();
            return;
        }
        view->field->setChecking(false);
        if (result.outcome == AuthResult::Outcome::Unavailable) {
            showMessage("비밀번호를 확인할 수 없습니다" + (result.message.empty() ? "" : " · " + result.message));
            return;
        }
        ++failures;
        if (options.biometric) options.biometric->passwordFailed();
        view->field->shake();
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
    uiui::wayland::Timer cooldown, biometricRetractDelay, biometricFadeDelay, expectation, unlock;
    std::vector<std::function<void()>> connections;
    struct Veiled {
        std::shared_ptr<uiui::View> view;
        double alpha;
    };
    std::vector<Veiled> veiled;
    std::string message;
    int failures = 0;
    bool unlocked = false;
    bool biometricWaitingDismiss = false;
    bool passwordFieldHidden = false;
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

void LockScreenController::veil(double alpha) {
    impl_->veil(alpha);
}

void LockScreenController::arrive(double since) {
    impl_->arrive(since);
}

std::shared_ptr<SilkWallpaperView> LockScreenController::becomeCurtain() {
    return impl_->becomeCurtain();
}

void LockScreenController::leave() {
    if (!impl_->unlocked) impl_->fadeControls();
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
        .userName = impl_->options.userName,
        .lumenId = lumenIdPhaseName(view.lumenId->phase()),
        .dots = view.field->shownDots(),
        .light = view.traitCollection().userInterfaceStyle != uiui::UserInterfaceStyle::Dark,
        .capsLock = impl_->input.capsLock(),
        .checking = impl_->auth.isBusy(),
        .media = view.media->isShown(),
        .coolingDown = impl_->cooldown.isActive(),
        .unlocked = impl_->unlocked,
        .powerMenu = view.power->isOpen(),
        .failures = impl_->failures,
        .wallpapers = view.wallpaper->rasterizations(),
        .lightGlass = view.lightGlass.value_or(false),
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
    if (!impl_->passwordFieldHidden) add("submit", view->field->submitButton());
    if (impl_->biometricWaitingDismiss) add("dismiss", view->dismissPill->button());
    if (view->lumenId->isVisible() && view->lumenId->isActionable()) add("lumen-id", view->lumenId->button());
    if (view->caption->isUserInteractionEnabled()) add("retry", view->caption->button());
    for (const auto &[name, control] : view->media->controls()) add(name, control);
    for (const auto &[name, control] : view->power->controls()) add(name, control);
    return points;
}

} // namespace os_lock
