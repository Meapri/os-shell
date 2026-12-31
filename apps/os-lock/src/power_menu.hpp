// One button in the corner. A click on it opens a menu above it: sleep, restart and shut down.
#pragma once

#include "view_helpers.hpp"

#include <array>
#include <vector>

namespace os_lock {

enum class PowerAction { Suspend, Reboot, PowerOff };

class PowerMenu final : public uiui::View {
public:
    static constexpr double kButton = 34;

    explicit PowerMenu(std::function<void(PowerAction)> perform);
    void assemble();

    bool isOpen() const { return open_; }
    void setOpen(bool open);
    // What can be clicked now
    std::vector<std::pair<const char *, std::shared_ptr<uiui::View>>> controls() const;

    // While it is open everything else is outside: a click there closes it, and does nothing more
    bool pointInside(ipr::Point point) const override { return open_ || View::pointInside(point); }
    void touchesBegan(const uiui::Touches &touches, const uiui::Event &event) override;

protected:
    void layoutSubviews() override;

private:
    struct Row {
        std::shared_ptr<PressableView> button;
        std::shared_ptr<SymbolView> icon;
        std::shared_ptr<uiui::Label> label;
    };

    std::shared_ptr<uiui::VisualEffectView> circle_ = makeGlass(kButton / 2), menu_;
    std::shared_ptr<PressableView> button_ = PressableView::create(kButton / 2);
    std::shared_ptr<SymbolView> icon_;
    std::array<Row, 3> rows_;
    bool open_ = false;
};

} // namespace os_lock
