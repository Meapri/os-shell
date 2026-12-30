#include "power_bar.hpp"

#include "UiUi/VisualEffects/GlassContainerEffect.h"

#include <algorithm>
#include <cmath>

namespace os_lock {
namespace {

struct Item {
    PowerAction action;
    const char *id, *glyph, *label, *confirm;
};
constexpr std::array<Item, 3> kItems{{
    {PowerAction::Suspend, "power/suspend", "moon.fill", "절전", ""},
    {PowerAction::Reboot, "power/reboot", "arrow.clockwise", "다시 시작", "한 번 더 누르면 다시 시작"},
    {PowerAction::PowerOff, "power/off", "power", "종료", "한 번 더 누르면 종료"},
}};

uiui::ButtonConfiguration configuration(const Item &item, bool confirming) {
    return buttonStyle(item.glyph, 16, PowerBar::kButton / 2, confirming ? item.confirm : item.label, type::strong,
                       confirming ? onjeom::paper : onjeom::ink);
}

double widthOf(const Item &item, bool confirming) {
    uiui::Label probe;
    probe.setFont(typeface(type::strong));
    probe.setText(confirming ? item.confirm : item.label);
    return std::ceil(probe.intrinsicContentSize().width) + 18 + 8 + 2 * 18;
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
    : perform_(std::move(perform)), confirmation_(loop, [this] { update(); }),
      container_(std::make_shared<uiui::VisualEffectView>(uiui::GlassContainerEffect::effectWithSpacing(8))) {}

void PowerBar::assemble() {
    addSubview(container_);
    const auto add = [&](Drop &drop, uiui::ButtonConfiguration style, std::function<void(PowerBar &)> action) {
        drop.glass = makeView<Glass>(uiui::GlassEffectStyle::Clear, kButton / 2);
        drop.button = makeView<LensButton>(std::move(style), [weak = weak_from_this(), run = std::move(action)] {
            if (const auto bar = std::static_pointer_cast<PowerBar>(weak.lock())) run(*bar);
        });
        drop.glass->contentView()->addSubview(drop.button);
        container_->contentView()->addSubview(drop.glass);
    };
    for (size_t index = 0; index < kItems.size(); ++index) {
        add(drops_[index], configuration(kItems[index], false), [action = kItems[index].action](PowerBar &bar) { bar.press(action); });
        drops_[index].glass->setHidden(true);
        drops_[index].button->setAlpha(0);
    }
    add(trigger_, buttonStyle("power", 18, kButton / 2), [](PowerBar &bar) { bar.setOpen(!bar.open_); });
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
    trigger_.button->setConfiguration(buttonStyle(open ? "xmark" : "power", open ? 16 : 18, kButton / 2));
    for (const auto &drop : drops_) {
        drop.button->resetFeedback();
        if (open) drop.glass->setHidden(false);
    }
    if (!window()) {
        arrange(open);
        for (const auto &drop : drops_) drop.glass->setHidden(!open);
        return;
    }
    uiui::View::animateSpring(open ? .24 : .2, open ? .14 : 0, 0, 0,
                              {uiui::AnimationCurve::EaseOut, 1, false, false, false, true}, [this, open] { arrange(open); },
                              [weak = weak_from_this(), generation](bool) {
                                  const auto bar = std::static_pointer_cast<PowerBar>(weak.lock());
                                  if (!bar || bar->open_ || bar->generation_ != generation) return;
                                  for (const auto &drop : bar->drops_) drop.glass->setHidden(true);
                              });
}

void PowerBar::update() {
    for (size_t index = 0; index < kItems.size(); ++index) {
        const bool armed = confirmation_.armed() == kItems[index].action;
        drops_[index].button->setConfiguration(configuration(kItems[index], armed));
        drops_[index].button->setFill(armed ? std::optional<Role>(onjeom::danger) : std::nullopt);
    }
    setNeedsLayout();
}

std::string PowerBar::hint() const {
    const auto armed = confirmation_.armed();
    return armed ? kItems[size_t(*armed)].confirm : "";
}

ipr::Rect PowerBar::frameOf(size_t index, bool open) const {
    const double right = bounds().size.width;
    if (!open) return {right - kButton, 0, kButton, kButton};
    // They grow to the left only: a second click on the same spot lands on the same drop
    const double width = std::min(right, widthOf(kItems[index], confirmation_.armed() == kItems[index].action));
    return snapped({right - width, double(index + 1) * (kButton + kGap), width, kButton}, *this);
}

void PowerBar::arrange(bool open) {
    for (size_t index = 0; index < kItems.size(); ++index) {
        const auto frame = frameOf(index, open);
        drops_[index].glass->setFrame(frame);
        drops_[index].button->setFrame({0, 0, frame.size.width, frame.size.height});
        drops_[index].button->setAlpha(open ? 1 : 0);
    }
}

void PowerBar::layoutSubviews() {
    container_->setFrame(bounds());
    trigger_.glass->setFrame({bounds().size.width - kButton, 0, kButton, kButton});
    trigger_.button->setFrame({0, 0, kButton, kButton});
    arrange(open_);
}

std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> PowerBar::controls() const {
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> result{{"power/menu", trigger_.button}};
    if (!open_) return result;
    for (size_t index = 0; index < kItems.size(); ++index) result.emplace_back(kItems[index].id, drops_[index].button);
    return result;
}

} // namespace os_lock
