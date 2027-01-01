#include "power_menu.hpp"

namespace os_lock {
namespace {

constexpr double kWidth = 156, kRow = 38, kInset = 5, kRadius = 19, kGap = 8;
constexpr double kHeight = 3 * kRow + 2 * kInset;

struct Info {
    PowerAction action;
    const char *id, *symbol, *label;
};
constexpr std::array<Info, 3> kActions{{
    {PowerAction::Suspend, "power/suspend", "moon.fill", "절전"},
    {PowerAction::Reboot, "power/reboot", "arrow.clockwise", "다시 시작"},
    {PowerAction::PowerOff, "power/off", "power", "종료"},
}};

// Out of the button, which is below its right corner
ipr::Transform3D shrunk(double scale) {
    auto transform = ipr::Transform3D::scale(scale, scale);
    transform.m41 = (1 - scale) * (kWidth - PowerMenu::kButton) / 2;
    transform.m42 = (1 - scale) * (kHeight + PowerMenu::kButton) / 2;
    return transform;
}

} // namespace

PowerMenu::PowerMenu(std::function<void(PowerAction)> perform) : menu_(makeGlass(kRadius)) {
    const PressableView::Fill fill{
        .rest = uiui::Color::clear(), .hovered = ShellPalette::hovered, .pressed = ShellPalette::pressed};
    button_->setFill(fill);
    button_->onPrimary = [this] { setOpen(!open_); };
    icon_ = makeView<SymbolView>("power", 15, ShellPalette::primary, uiui::ImageSymbolWeight::Semibold);
    button_->addSubview(icon_);
    circle_->contentView()->addSubview(button_);
    for (size_t index = 0; index < rows_.size(); ++index) {
        auto &row = rows_[index];
        row.button = PressableView::create(kRadius - kInset);
        row.button->setFill(fill);
        row.button->onPrimary = [this, perform, action = kActions[index].action] {
            setOpen(false);
            perform(action);
        };
        row.icon = makeView<SymbolView>(kActions[index].symbol, 14, ShellPalette::primary, uiui::ImageSymbolWeight::Semibold);
        row.label = makeLabel(14, uiui::FontWeight::Medium, ShellPalette::primary);
        row.label->setText(kActions[index].label);
        row.button->addSubview(row.icon);
        row.button->addSubview(row.label);
        menu_->contentView()->addSubview(row.button);
    }
    menu_->setAlpha(0);
    menu_->setTransform(shrunk(0.4));
}

void PowerMenu::assemble() {
    addSubview(menu_);
    addSubview(circle_);
}

void PowerMenu::setOpen(bool open) {
    if (open == open_) return;
    open_ = open;
    for (const auto &row : rows_) row.button->resetInteraction();
    const uiui::AnimationOptions fromHere(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
    if (open) {
        uiui::View::animateSpring(0.34, 0.16, 0, 0, fromHere, [this] { menu_->setTransform(ipr::Transform3D::identity); });
        uiui::View::animate(0.12, 0, fromHere, [this] { menu_->setAlpha(1); });
    } else {
        uiui::View::animate(0.16, 0, fromHere, [this] {
            menu_->setTransform(shrunk(0.6));
            menu_->setAlpha(0);
        });
    }
}

void PowerMenu::touchesBegan(const uiui::Touches &, const uiui::Event &) { setOpen(false); }

std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> PowerMenu::controls() const {
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> controls{{"power", button_}};
    if (!open_) return controls;
    for (size_t index = 0; index < rows_.size(); ++index) controls.emplace_back(kActions[index].id, rows_[index].button);
    return controls;
}

void PowerMenu::layoutSubviews() {
    circle_->setFrame({0, 0, kButton, kButton});
    button_->setFrame({0, 0, kButton, kButton});
    icon_->setBox({0, 0, kButton, kButton});
    // Not its frame: it may be on its way in or out
    menu_->setBounds({0, 0, kWidth, kHeight});
    menu_->setCenter({kButton - kWidth / 2, -kGap - kHeight / 2});
    for (size_t index = 0; index < rows_.size(); ++index) {
        const auto &row = rows_[index];
        row.button->setFrame({kInset, kInset + double(index) * kRow, kWidth - 2 * kInset, kRow});
        row.icon->setBox({10, 0, 18, kRow});
        row.label->setFrame(snapped({38, 0, kWidth - 2 * kInset - 44, kRow}, *this));
    }
}

} // namespace os_lock
