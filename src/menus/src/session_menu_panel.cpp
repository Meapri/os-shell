#include "os_shell/menus/session_menu_panel.hpp"

#include "kit.hpp"
#include "os_shell/glass.hpp"
#include "panel_surface.hpp"

#include <malloc.h>
#include <xkbcommon/xkbcommon.h>

#include <array>
#include <chrono>
#include <optional>

// One sheet in the middle of the screen: a heading and five buttons. What ends the session asks once more in place, and
// only then there is a solid button, the one that does it.
namespace os_shell {
namespace {
namespace wl = uiui::wayland;
using menus::PanelButton;
using uiui::FontWeight;
using uiui::View;

constexpr int kWidth = 300, kHeight = 288;
constexpr double kPad = 20, kInner = kWidth - 2 * kPad;
constexpr double kFirst = 56, kButton = 36, kStep = kButton + 8;

using System = os_services::SystemControlService;
struct Choice {
    const char *title;
    const char *symbol;
    xkb_keysym_t key;
    void (System::*perform)();
    // Set for what ends the session, and asks for the same choice again
    const char *question, *outcome, *failure;
};

constexpr std::array<Choice, 5> choices{{
    {"잠그기", "lock.fill", XKB_KEY_l, &System::lockScreen, nullptr, nullptr, nullptr},
    {"절전", "moon.fill", XKB_KEY_s, &System::suspend, nullptr, nullptr, "절전으로 들어가지 못했습니다"},
    {"로그아웃", "rectangle.portrait.and.arrow.right", XKB_KEY_o, &System::logOut, "로그아웃할까요?",
     "열려 있는 작업을 마치고 로그아웃합니다.\n저장하지 않은 내용은 사라집니다.", nullptr},
    {"다시 시작", "arrow.clockwise", XKB_KEY_r, &System::reboot, "다시 시작할까요?",
     "열려 있는 작업을 마치고 다시 시작합니다.\n저장하지 않은 내용은 사라집니다.", "다시 시작하지 못했습니다"},
    {"전원 끄기", "power", XKB_KEY_p, &System::powerOff, "전원을 끌까요?",
     "열려 있는 작업을 마치고 전원을 끕니다.\n저장하지 않은 내용은 사라집니다.", "전원을 끄지 못했습니다"},
}};
constexpr size_t kCancel = choices.size();

double topOf(size_t index) { return kFirst + kStep * double(index); }
// Next to the action, in one of the two places its neighbours leave
double cancelTop(size_t armed) { return topOf(armed == 2 ? 3 : armed - 1); }
} // namespace

struct SessionMenuPanel::Impl {
    explicit Impl(ShellContext &context) : context_(context) {
        if (auto *system = context_.services.system)
            connections_.on(system->failed, [this](const std::string &reason) { failed(reason); });
    }

    void build(View &root) {
        glass_ = menus::makeGlass();
        glass_.setFrame({0, 0, kWidth, kHeight});
        root.addSubview(glass_.sheet);
        title_ = menus::put(*glass_.body, menus::makeLabel(17, FontWeight::Semibold), {kPad, 20, kInner, 24});
        outcome_ = menus::put(*glass_.body, menus::makeLabel(12, FontWeight::Medium, menus::tone::sub()), {kPad, 50, kInner, 38});
        outcome_->setNumberOfLines(2);
        for (size_t i = 0; i < buttons_.size(); ++i) {
            const bool cancel = i == kCancel;
            auto &button = buttons_[i];
            button = PanelButton::create({.title = cancel ? "취소" : choices[i].title, .symbol = cancel ? "xmark" : choices[i].symbol,
                                          .height = kButton, .points = 12.5, .symbolPoints = 14, .leading = true},
                                         [this, i] { i == kCancel ? disarm() : click(i); });
            button->setExclusiveTouch(true);
            menus::put(*glass_.body, button, {kPad, cancel ? 0 : topOf(i), kInner, kButton});
        }
    }

    void update() {
        const bool asking = armed_.has_value();
        title_->setText(asking ? choices[*armed_].question : "세션");
        outcome_->setHidden(!asking);
        if (asking) outcome_->setText(choices[*armed_].outcome);
        for (size_t i = 0; i < choices.size(); ++i) {
            buttons_[i]->setHidden(asking && armed_ != i);
            buttons_[i]->setLook(armed_ == i ? PanelButton::Look::Solid : PanelButton::Look::Fill);
            buttons_[i]->setFocused(!asking && selected_ == i);
        }
        buttons_[kCancel]->setHidden(!asking);
        if (asking) buttons_[kCancel]->setFrame({kPad, cancelTop(*armed_), kInner, kButton});
    }

    void focus(size_t index) {
        armed_.reset();
        selected_ = index;
        update();
    }

    void disarm() {
        if (!armed_) return;
        armed_.reset();
        update();
    }

    // The second half of a double click is not a second thought
    void click(size_t index) {
        const auto now = std::chrono::steady_clock::now();
        if (armed_ == index && now - armedAt_ < std::chrono::milliseconds(400)) return;
        selected_.reset();
        choose(index);
    }

    void choose(size_t index) {
        if (!visible()) return;
        if (choices[index].question && armed_ != index) {
            armed_ = index;
            armedAt_ = std::chrono::steady_clock::now();
            update();
            return;
        }
        // Submit exactly once, after giving the compositor its keyboard back.
        surface_->dismiss([this, index] {
            auto *system = context_.services.system;
            if (!system) return;
            submitted_ = index;
            (system->*choices[index].perform)();
        });
    }

    // The machine said no. The menu comes back with nothing armed and says so in its first line.
    void failed(const std::string &reason) {
        if (!submitted_ || !reason.starts_with("systemctl") || !choices[*submitted_].failure) return;
        const size_t index = *submitted_;
        open();
        title_->setText(choices[index].failure);
    }

    bool key(const wl::KeyInput &input) {
        if (!visible() || !input.pressed || input.modifiers & (wl::ModifierLogo | wl::ModifierControl | wl::ModifierAlt))
            return false;
        const auto sym = xkb_keysym_to_lower(input.keysym);
        constexpr size_t count = choices.size();
        const auto here = armed_ ? armed_ : selected_;
        if (sym == XKB_KEY_Escape) {
            if (!input.repeats) {
                if (armed_) disarm();
                else close();
            }
        } else if (sym == XKB_KEY_Up || sym == XKB_KEY_Left || sym == XKB_KEY_ISO_Left_Tab ||
                   (sym == XKB_KEY_Tab && input.modifiers & wl::ModifierShift)) {
            focus((here.value_or(0) + count - 1) % count);
        } else if (sym == XKB_KEY_Down || sym == XKB_KEY_Right || sym == XKB_KEY_Tab) {
            focus(here ? (*here + 1) % count : 0);
        } else if (sym == XKB_KEY_Home || sym == XKB_KEY_End) {
            focus(sym == XKB_KEY_Home ? 0 : count - 1);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) {
            if (!input.repeats && here) choose(*here);
        } else {
            for (size_t i = 0; i < count; ++i) {
                if (sym == choices[i].key || sym == XKB_KEY_1 + i || sym == XKB_KEY_KP_1 + i) {
                    if (!input.repeats) choose(i);
                    return true;
                }
            }
            return false;
        }
        return true;
    }

    void open() {
        if (visible()) return;
        if (!surface_) {
            wl::LayerConfig config;
            config.nameSpace = "os-session";
            config.layer = wl::Layer::Overlay;
            config.size = {kWidth, kHeight};
            config.keyboard = wl::KeyboardInteractivity::Exclusive;
            surface_ = std::make_unique<menus::PanelSurface>(context_, config, [this](View &root) { build(root); },
                                                             std::nullopt);
            surface_->host().setGlassProfile(glass_.sheet, kGlassProfile);
            surface_->host().setAdaptiveAppearance(true);
            // Let Wayland draw the cursor and UiUi arbitrate native hover regions.
            surface_->host().windowScene()->setDrawsPointer(false);
            surface_->host().windowScene()->setPointerLocked(false);
            surface_->host().setKeyHandler([this](const auto &input) { return key(input); });
            surface_->onHidden = [this] {
                armed_.reset();
                for (const auto &button : buttons_)
                    if (button) button->settle();
            };
            surface_->onIdle = [this] { teardown(); };
            if (appearance_) surface_->setAppearance(*appearance_);
        }
        selected_.reset();
        armed_.reset();
        submitted_.reset();
        update();
        // Only the sheet's opacity moves: a sheet of glass keeps its size and its place
        View::performWithoutAnimation([this] { glass_.sheet->setAlpha(0); });
        surface_->present();
        menus::ease(.16, [this] { glass_.sheet->setAlpha(1); });
    }

    void teardown() {
        if (!surface_ || visible()) return;
        auto oldSurface = std::move(surface_);
        retiredFrames_ += oldSurface->host().surface().stats().presents;
        title_.reset();
        outcome_.reset();
        buttons_ = {};
        glass_ = {};
        oldSurface.reset();
        ::malloc_trim(0);
    }

    void close() {
        if (visible()) surface_->dismiss();
    }

    bool visible() const { return surface_ && surface_->isPresented(); }

    ShellContext &context_;
    std::optional<bool> appearance_;
    // Where the arrow keys are, what waits for its second press, and what the machine was asked for
    std::optional<size_t> selected_, armed_, submitted_;
    std::chrono::steady_clock::time_point armedAt_;
    menus::Glass glass_;
    std::shared_ptr<uiui::Label> title_, outcome_;
    std::array<std::shared_ptr<PanelButton>, choices.size() + 1> buttons_; // and the one that cancels
    std::unique_ptr<menus::PanelSurface> surface_;
    menus::Connections connections_;
    uint64_t retiredFrames_ = 0;
};

SessionMenuPanel::SessionMenuPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
SessionMenuPanel::~SessionMenuPanel() = default;
void SessionMenuPanel::open() { if (impl_) impl_->open(); }
void SessionMenuPanel::close() { if (impl_) impl_->close(); }
void SessionMenuPanel::toggle() { setVisible(!isVisible()); }
void SessionMenuPanel::setVisible(bool visible) { visible ? open() : close(); }
bool SessionMenuPanel::isVisible() const { return impl_ && impl_->visible(); }
void SessionMenuPanel::setAppearance(bool light) {
    if (!impl_) return;
    if (impl_->surface_) impl_->surface_->setAppearance(light);
    else impl_->appearance_ = light;
}
uiui::LinuxHost *SessionMenuPanel::host() const {
    return impl_ && impl_->surface_ ? &impl_->surface_->host() : nullptr;
}
uint64_t SessionMenuPanel::retiredFrames() const { return impl_ ? impl_->retiredFrames_ : 0; }
void SessionMenuPanel::shutdown() { impl_.reset(); }

} // namespace os_shell
