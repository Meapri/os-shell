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

// One button in the corner. Pressed, it opens a menu on Regular glass right below itself. What ends the session asks once
// more, in the row that was pressed.
class PowerBar final : public uiui::View {
public:
    static constexpr double kButton = 36, kGap = 6;      // the button, and what is between it and the menu
    static constexpr double kInset = 6, kRow = 38;       // of the menu
    static constexpr double kWidth = 236, kHeight = kButton + kGap + 3 * kRow + 2 * kInset;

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
    void update();
    void press(PowerAction action);

    std::function<void(PowerAction)> perform_;
    PowerConfirmation confirmation_;
    std::shared_ptr<Glyph> glyph_ = makeView<Glyph>("power", 15);
    std::shared_ptr<uiui::Button> trigger_;
    std::shared_ptr<uiui::VisualEffectView> menu_ = regularGlass(kInset + kRow / 2);
    std::array<std::shared_ptr<uiui::Button>, 3> rows_;
    bool open_ = false;
    int generation_ = 0;
};

} // namespace os_lock
