#pragma once

#include "UiUiLinux/EventLoop.h"
#include "view_helpers.hpp"

#include <array>
#include <chrono>
#include <optional>
#include <vector>

namespace os_lock {

enum class PowerAction { Suspend, Reboot, PowerOff };

class PowerConfirmation {
public:
    static constexpr std::chrono::milliseconds kTimeout{4000};

    PowerConfirmation(uiui::wayland::EventLoop &loop, std::function<void()> changed,
                      std::chrono::milliseconds timeout = kTimeout);
    bool click(PowerAction action);
    void cancel();
    std::optional<PowerAction> armed() const { return armed_; }

private:
    std::optional<PowerAction> armed_;
    std::function<void()> changed_;
    std::chrono::milliseconds timeout_;
    uiui::wayland::Timer timer_;
};

// One round button in the corner. Pressed, three drops part from it downwards: they are one body of glass until they
// are farther from each other than the container's spacing. What ends the session asks once more where it was pressed.
class PowerBar final : public uiui::View {
public:
    static constexpr double kButton = 44, kGap = 12;
    static constexpr double kWidth = 224, kHeight = 4 * kButton + 3 * kGap;

    PowerBar(uiui::wayland::EventLoop &loop, std::function<void(PowerAction)> perform);
    void assemble();

    PowerConfirmation &confirmation() { return confirmation_; }
    bool isOpen() const { return open_; }
    void setOpen(bool open);
    std::string hint() const;
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> controls() const;

protected:
    void layoutSubviews() override;

private:
    struct Drop {
        std::shared_ptr<Glass> glass;
        std::shared_ptr<LensButton> button;
    };
    void update();
    void press(PowerAction action);
    void arrange(bool open);
    ipr::Rect frameOf(size_t index, bool open) const;

    std::function<void(PowerAction)> perform_;
    PowerConfirmation confirmation_;
    std::shared_ptr<uiui::VisualEffectView> container_;
    std::array<Drop, 3> drops_;
    Drop trigger_;
    bool open_ = false;
    int generation_ = 0;
};

} // namespace os_lock
