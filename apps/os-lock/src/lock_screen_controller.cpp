#include "lock_screen_controller.hpp"

#include "clock_view.hpp"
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
#include <filesystem>
#include <limits>
#include <string_view>

namespace os_lock {
namespace {

using namespace std::chrono_literals;

constexpr double kAvatar = 52;
constexpr double kFadeOut = 0.30;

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
        icon_ = makeView<SymbolView>("person.fill", 25, ink(ShellPalette::inkPrimary));
        ring_->contentView()->addSubview(icon_);
        std::error_code error;
        if (const auto image = std::filesystem::is_regular_file(picture, error) ? uiui::Image::fromFile(picture) : nullptr) {
            face_ = std::make_shared<uiui::ImageView>(image);
            face_->setContentGravity(ipr::ContentGravity::ResizeAspectFill);
            face_->layer()->setCornerRadius(kAvatar / 2 - 2);
            face_->setClipsToBounds(true);
            ring_->contentView()->addSubview(face_);
            icon_->setHidden(true);
        }
        name_ = makeLabel(15, uiui::FontWeight::Semibold, ShellPalette::inkPrimary, uiui::TextAlignment::Center);
        name_->setText(name);
    }
    void assemble() {
        addSubview(ring_);
        addSubview(name_);
    }

protected:
    void layoutSubviews() override {
        ring_->setFrame(snapped({(kWidth - kAvatar) / 2, 0, kAvatar, kAvatar}, *this));
        icon_->setBox({0, 0, kAvatar, kAvatar});
        if (face_) face_->setFrame({2, 2, kAvatar - 4, kAvatar - 4});
        name_->setFrame(snapped({0, kAvatar + 8, kWidth, 20}, *this));
    }

private:
    std::shared_ptr<uiui::VisualEffectView> ring_ = makeGlass(kAvatar / 2);
    std::shared_ptr<SymbolView> icon_;
    std::shared_ptr<uiui::ImageView> face_;
    std::shared_ptr<uiui::Label> name_;
};

class LockScreenView final : public uiui::View {
public:
    std::shared_ptr<SilkWallpaperView> wallpaper = makeView<SilkWallpaperView>();
    std::shared_ptr<VignetteView> vignette = std::make_shared<VignetteView>();
    std::shared_ptr<ClockView> clock = makeView<ClockView>();
    std::shared_ptr<StatusPills> status = makeView<StatusPills>();
    std::shared_ptr<MediaCard> media;
    std::shared_ptr<ProfileView> profile;
    std::shared_ptr<PasswordField> field;
    std::shared_ptr<uiui::Label> message;
    std::shared_ptr<PowerBar> power;

    void assemble() {
        message = makeLabel(12.5, uiui::FontWeight::Semibold, [](bool light) {
            return light ? uiui::Color(0.76f, 0.07f, 0.13f) : uiui::Color(1, 0.45f, 0.45f);
        }, uiui::TextAlignment::Center);
        message->setAlpha(0);
        addSubview(wallpaper);
        for (const auto &view : overlays()) addSubview(view);
    }
    // Everything the desktop does not have
    std::vector<std::shared_ptr<uiui::View>> overlays() const {
        return {vignette, clock, status, media, profile, field, message, power};
    }

protected:
    void layoutSubviews() override {
        const auto size = bounds().size;
        const auto centered = [&](uiui::View &view, double y, double width, double height) {
            view.setFrame(snapped({(size.width - width) / 2, y, width, height}, *this));
        };
        wallpaper->setFrame({0, 0, size.width, size.height});
        vignette->setFrame({0, 0, size.width, size.height});
        status->setFrame(snapped({size.width - 18 - 320, 16, 320, StatusPills::kHeight}, *this));
        centered(*clock, std::clamp(size.height * 0.088, 48.0, 110.0), std::min(size.width, 640.0), ClockView::kHeight);

        double y = size.height - 18 - PowerBar::kHeight;
        centered(*power, y, PowerBar::kWidth, PowerBar::kHeight);
        y -= 14 + 18;
        centered(*message, y, 520, 18);
        y -= 10 + PasswordField::kHeight;
        // Not its frame: it may be shaking
        field->setBounds({0, 0, PasswordField::kWidth, PasswordField::kHeight});
        const auto box = snapped({(size.width - PasswordField::kWidth) / 2, y, PasswordField::kWidth, PasswordField::kHeight}, *this);
        field->setCenter({box.origin.x + PasswordField::kWidth / 2, box.origin.y + PasswordField::kHeight / 2});
        y -= 14 + ProfileView::kHeight;
        centered(*profile, y, ProfileView::kWidth, ProfileView::kHeight);
        y -= 22 + MediaCard::kHeight;
        centered(*media, y, MediaCard::kWidth, MediaCard::kHeight);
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

struct LockScreenController::Impl {
    Impl(uiui::wayland::EventLoop &eventLoop, LockScreenOptions given)
        : options(std::move(given)), auth(eventLoop, std::move(options.auth)),
          clock(eventLoop, [this] { showTime(); }), cooldown(eventLoop, [this] { showMessage("비밀번호를 다시 입력하세요"); }),
          unlock(eventLoop, [this] {
              if (const auto done = options.onUnlocked) done(); // may destroy this
          }) {
        completeOptions();
        input.setCapsLock(options.capsLock ? *options.capsLock : capsLockFromLeds());

        view = std::make_shared<LockScreenView>();
        if (options.silkPrefetch) view->wallpaper->setPrefetch(std::move(options.silkPrefetch));
        auto *mpris = options.greeterMode ? nullptr : options.mpris;
        view->media = makeView<MediaCard>(MediaCard::Actions{
            .previous = [mpris] { if (mpris) mpris->previous(); },
            .playPause = [mpris] { if (mpris) mpris->playPause(); },
            .next = [mpris] { if (mpris) mpris->next(); },
        });
        view->profile = makeView<ProfileView>(options.userName, options.avatarPath);
        view->field = makeView<PasswordField>([this] { submit(); });
        view->power = makeView<PowerBar>(eventLoop, options.onPower);
        view->assemble();
        view->status->setCapsLock(input.capsLock());
        showTime();
        connectServices();
    }

    ~Impl() {
        for (const auto &disconnect : connections) disconnect();
        // A handler of the views may still be running, and they can outlive this
        view->field->submitButton()->onPrimary = {};
    }

    void completeOptions() {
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
            if (options.userName.empty() && user) options.userName = user->pw_name;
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
    }

    void handleKey(const uiui::wayland::KeyInput &key) {
        if (unlocked) return;
        if (auth.isBusy()) {
            input.track(key);
        } else if (input.handle(key) == PasswordInput::Effect::Submit) {
            submit();
        } else {
            view->field->setCharacters(input.secret().characters());
        }
        if (key.pressed && key.keysym == XKB_KEY_Escape) view->power->confirmation().cancel();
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
        auth.authenticate(input.take(), [this](const AuthResult &result) { finish(result); });
        view->field->setCharacters(0);
        view->field->setChecking(true);
        showMessage("");
    }

    void finish(const AuthResult &result) {
        if (result.ok()) {
            unlocked = true;
            for (const auto &overlay : view->overlays()) fade(overlay, 0, kFadeOut);
            // Not the end of the animation: a surface that is not visible gets no frames.
            unlock.start(std::chrono::milliseconds(int(kFadeOut * 1000) + 20));
            return;
        }
        view->field->setChecking(false);
        if (result.outcome == AuthResult::Outcome::Unavailable) {
            showMessage("비밀번호를 확인할 수 없습니다" + (result.message.empty() ? "" : " · " + result.message));
            return;
        }
        ++failures;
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
    uiui::wayland::Timer cooldown, unlock;
    std::vector<std::function<void()>> connections;
    std::string message;
    int failures = 0;
    bool unlocked = false;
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
    add("submit", view->field->submitButton());
    for (const auto &[name, control] : view->media->controls()) add(name, control);
    for (const auto &[name, control] : view->power->controls()) add(name, control);
    return points;
}

} // namespace os_lock
