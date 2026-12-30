#include "power_bar.hpp"

namespace os_lock {
namespace {

struct Info {
    PowerAction action;
    const char *id, *symbol, *label, *confirm;
};
constexpr std::array<Info, 3> kActions{{
    {PowerAction::Suspend, "power/suspend", "moon.fill", "절전", "한 번 더 누르면 절전"},
    {PowerAction::Reboot, "power/reboot", "arrow.clockwise", "다시 시작", "한 번 더 누르면 다시 시작"},
    {PowerAction::PowerOff, "power/off", "power", "종료", "한 번 더 누르면 종료"},
}};

uiui::Color captionInk(bool light) {
    return light ? uiui::Color(0.08f, 0.09f, 0.13f, 0.74f) : uiui::Color(1, 1, 1, 0.74f);
}

} // namespace

PowerConfirmation::PowerConfirmation(uiui::wayland::EventLoop &loop, std::function<void()> changed,
                                     std::chrono::milliseconds timeout)
    : changed_(std::move(changed)), timeout_(timeout), timer_(loop, [this] { cancel(); }) {}

bool PowerConfirmation::click(PowerAction action) {
    if (armed_ == action) {
        cancel();
        return true;
    }
    armed_ = action;
    timer_.start(timeout_);
    changed_();
    return false;
}

void PowerConfirmation::cancel() {
    if (!armed_) return;
    armed_.reset();
    timer_.stop();
    changed_();
}

PowerBar::PowerBar(uiui::wayland::EventLoop &loop, std::function<void(PowerAction)> perform)
    : confirmation_(loop, [this] { update(); }) {
    for (size_t index = 0; index < items_.size(); ++index) {
        const auto &info = kActions[index];
        auto &item = items_[index];
        item.glass = makeGlass(kButton / 2);
        item.button = PressableView::create(kButton / 2);
        item.button->onPrimary = [this, perform, action = info.action] {
            if (confirmation_.click(action)) perform(action);
        };
        item.icon = makeView<SymbolView>(info.symbol, 15, ink(ShellPalette::inkPrimary), uiui::ImageSymbolWeight::Semibold);
        item.button->addSubview(item.icon);
        item.glass->contentView()->addSubview(item.button);
        item.label = makeLabel(11, uiui::FontWeight::Medium, captionInk, uiui::TextAlignment::Center);
        item.label->setText(info.label);
    }
    hint_ = makeLabel(11.5, uiui::FontWeight::Semibold, ShellPalette::inkPrimary, uiui::TextAlignment::Center);
    update();
}

void PowerBar::assemble() {
    for (const auto &item : items_) {
        addSubview(item.glass);
        addSubview(item.label);
    }
    addSubview(hint_);
}

void PowerBar::update() {
    const auto armed = confirmation_.armed();
    using uiui::Color;
    for (size_t index = 0; index < items_.size(); ++index) {
        const auto &item = items_[index];
        const bool lit = armed == kActions[index].action;
        const bool ends = kActions[index].action != PowerAction::Suspend; // closes everything that is open
        if (lit) {
            const auto color = ink(ends ? ShellPalette::red : ShellPalette::accent);
            item.button->setFill({.rest = color, .hovered = color, .pressed = color});
            hint_->setText(kActions[index].confirm);
        } else {
            item.button->setFill({
                .rest = Color::clear(),
                .hovered = ink(ShellPalette::surfaceHover),
                .pressed = ink([](bool light) { return light ? Color(0, 0, 0, 0.16f) : Color(1, 1, 1, 0.26f); }),
            });
        }
        item.icon->setTintColor(lit ? Color::white() : ink(ShellPalette::inkPrimary));
        item.label->setHidden(armed.has_value());
    }
    hint_->setHidden(!armed);
}

std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> PowerBar::controls() const {
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> controls;
    for (size_t index = 0; index < items_.size(); ++index) controls.emplace_back(kActions[index].id, items_[index].button);
    return controls;
}

void PowerBar::layoutSubviews() {
    for (size_t index = 0; index < items_.size(); ++index) {
        const auto &item = items_[index];
        const double x = double(index) * kPitch;
        item.glass->setFrame(snapped({x + (kPitch - kButton) / 2, 0, kButton, kButton}, *this));
        item.button->setFrame({0, 0, kButton, kButton});
        item.icon->setBox({0, 0, kButton, kButton});
        item.label->setFrame(snapped({x, kButton + 6, kPitch, 15}, *this));
    }
    hint_->setFrame(snapped({0, kButton + 6, kWidth, 15}, *this));
}

} // namespace os_lock
