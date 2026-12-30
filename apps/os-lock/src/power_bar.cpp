#include "power_bar.hpp"

namespace os_lock {
namespace {

using uiui::ButtonConfiguration;

struct Item {
    PowerAction action;
    const char *id, *glyph, *label, *confirm;
};
constexpr std::array<Item, 3> kItems{{
    {PowerAction::Suspend, "power/suspend", "moon.fill", "절전", ""},
    {PowerAction::Reboot, "power/reboot", "arrow.clockwise", "다시 시작", "한 번 더 누르면 다시 시작"},
    {PowerAction::PowerOff, "power/off", "power", "종료", "한 번 더 누르면 종료"},
}};

ButtonConfiguration row(const Item &item, bool confirming) {
    auto style = buttonStyle(confirming ? ButtonConfiguration::Style::Filled : ButtonConfiguration::Style::Plain, item.glyph, 15,
                             PowerBar::kRow / 2, confirming ? item.confirm : item.label);
    style.contentInsets = {0, 14, 0, 14};
    return style;
}

// Where the menu comes from: the button at its upper right corner
ipr::Transform3D folded(ipr::Size menu) {
    constexpr double kScale = .86;
    return concat(ipr::Transform3D::scale(kScale, kScale),
                  ipr::Transform3D::translation(menu.width * (1 - kScale) / 2, -menu.height * (1 - kScale) / 2));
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
    : perform_(std::move(perform)), confirmation_(loop, [this] { update(); }) {}

void PowerBar::assemble() {
    // An action may close the menu or end the lock screen, so it holds on to nothing
    const auto button = [this](auto style, std::function<void(PowerBar &)> action) {
        return makeButton(std::move(style), [weak = weak_from_this(), run = std::move(action)] {
            if (const auto bar = std::static_pointer_cast<PowerBar>(weak.lock())) run(*bar);
        });
    };
    trigger_ = button(ButtonConfiguration{}, [](PowerBar &bar) { bar.setOpen(!bar.open_); });
    auto round = buttonStyle(ButtonConfiguration::Style::Plain, {}, 0, kButton / 2);
    trigger_->setConfiguration(std::move(round));
    addSubview(glyph_);
    addSubview(trigger_);
    for (size_t index = 0; index < kItems.size(); ++index) {
        rows_[index] = button(row(kItems[index], false), [action = kItems[index].action](PowerBar &bar) { bar.press(action); });
        rows_[index]->setContentHorizontalAlignment(uiui::ButtonHorizontalAlignment::Left);
        menu_->contentView()->addSubview(rows_[index]);
    }
    menu_->setHidden(true);
    menu_->setAlpha(0);
    addSubview(menu_);
}

void PowerBar::press(PowerAction action) {
    if (!open_) return;
    if (action != PowerAction::Suspend && !confirmation_.click(action)) return;
    setOpen(false);
    if (perform_) perform_(action);
}

void PowerBar::setOpen(bool open) {
    if (open_ == open) return;
    open_ = open;
    const int generation = ++generation_;
    confirmation_.cancel();
    const auto arrive = [this, open] {
        menu_->setAlpha(open ? 1 : 0);
        menu_->setTransform(open ? ipr::Transform3D() : folded(menu_->bounds().size));
    };
    menu_->setUserInteractionEnabled(open);
    if (!window()) {
        menu_->setHidden(!open);
        return arrive();
    }
    if (open && menu_->isHidden()) {
        menu_->setTransform(folded(menu_->bounds().size));
        menu_->setHidden(false);
    }
    uiui::View::animateSpring(open ? .26 : .18, open ? .16 : 0, 0, 0,
                              {uiui::AnimationCurve::EaseOut, 1, false, false, false, true}, arrive,
                              [weak = weak_from_this(), generation](bool) {
                                  const auto bar = std::static_pointer_cast<PowerBar>(weak.lock());
                                  if (bar && !bar->open_ && bar->generation_ == generation) bar->menu_->setHidden(true);
                              });
}

void PowerBar::update() {
    for (size_t index = 0; index < kItems.size(); ++index) {
        rows_[index]->setConfiguration(row(kItems[index], confirmation_.armed() == kItems[index].action));
    }
}

std::string PowerBar::hint() const {
    const auto armed = confirmation_.armed();
    return armed ? kItems[size_t(*armed)].confirm : "";
}

void PowerBar::layoutSubviews() {
    const double width = bounds().size.width;
    const ipr::Rect corner{width - kButton, 0, kButton, kButton};
    trigger_->setFrame(corner);
    glyph_->setFrame(corner);
    place(*menu_, {0, kButton + kGap, width, bounds().size.height - kButton - kGap});
    for (size_t index = 0; index < rows_.size(); ++index) {
        rows_[index]->setFrame({kInset, kInset + double(index) * kRow, width - 2 * kInset, kRow});
    }
}

std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> PowerBar::controls() const {
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> result{{"power/menu", trigger_}};
    if (!open_) return result;
    for (size_t index = 0; index < kItems.size(); ++index) result.emplace_back(kItems[index].id, rows_[index]);
    return result;
}

} // namespace os_lock
