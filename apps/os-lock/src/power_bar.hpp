// Sleep, restart and shut down. The first click only asks for a second one, within four seconds.
#pragma once

#include "UiUiLinux/EventLoop.h"
#include "view_helpers.hpp"

#include <array>
#include <chrono>
#include <optional>

namespace os_lock {

enum class PowerAction { Suspend, Reboot, PowerOff };

class PowerConfirmation {
public:
    static constexpr std::chrono::milliseconds kTimeout{4000};

    // `changed` runs when it is armed, disarmed or runs out
    PowerConfirmation(uiui::wayland::EventLoop &loop, std::function<void()> changed,
                      std::chrono::milliseconds timeout = kTimeout);

    // True for the second click in time on the same action, which is then to be carried out
    bool click(PowerAction action);
    void cancel();
    std::optional<PowerAction> armed() const { return armed_; }

private:
    std::optional<PowerAction> armed_;
    std::function<void()> changed_;
    std::chrono::milliseconds timeout_;
    uiui::wayland::Timer timer_;
};

class PowerBar final : public uiui::View {
public:
    static constexpr double kButton = 38, kPitch = 74, kWidth = 3 * kPitch, kHeight = kButton + 22;

    PowerBar(uiui::wayland::EventLoop &loop, std::function<void(PowerAction)> perform);
    void assemble();

    PowerConfirmation &confirmation() { return confirmation_; }
    std::string hint() const { return confirmation_.armed() ? hint_->text() : ""; }
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> controls() const;

protected:
    void layoutSubviews() override;

private:
    struct Item {
        std::shared_ptr<uiui::VisualEffectView> glass;
        std::shared_ptr<PressableView> button;
        std::shared_ptr<SymbolView> icon;
        std::shared_ptr<uiui::Label> label;
    };
    void update();

    PowerConfirmation confirmation_;
    std::array<Item, 3> items_;
    std::shared_ptr<uiui::Label> hint_;
};

} // namespace os_lock
