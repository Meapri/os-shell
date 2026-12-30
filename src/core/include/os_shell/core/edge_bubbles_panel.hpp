// The windows parked in special:bubble, as glass circles on the screen's edge. Left click brings one back as
// a floating window, right click closes it. Unmapped, without video memory, while nothing is parked.
#pragma once

#include "os_shell/core/ui_helpers.hpp"

#include <string>
#include <vector>

namespace os_shell::core {

class EdgeBubblesPanel final : public PanelInterface {
public:
    static constexpr int kWidth = 60, kHeight = 320;
    static constexpr int kBubble = 48, kGap = 8;
    static constexpr int kSlots = 5; // circles that fit; with more windows the last one turns the page

    explicit EdgeBubblesPanel(ShellContext &context);
    ~EdgeBubblesPanel() override;

    void setAppearance(bool lightMode) override;
    // False keeps it away even while windows are parked.
    void setVisible(bool visible) override;
    bool isVisible() const override;
    void shutdown() override;

    uiui::LinuxHost *host() const { return host_.get(); }
    uiui::LinuxHost *tooltipHost() const { return tipHost_.get(); }
    // What the circles show, top to bottom: window addresses, and "+N" for the page turner
    std::vector<std::string> slots() const;

private:
    struct Item {
        std::string address, appClass, title;
        bool operator==(const Item &) const = default;
    };
    struct Bubble {
        std::shared_ptr<uiui::VisualEffectView> glass;
        std::shared_ptr<PressableView> button;
        std::shared_ptr<uiui::ImageView> icon;
        std::shared_ptr<uiui::Label> letter;
        std::string address, icon_; // what is drawn right now
    };

    void sync();
    void layout();
    void showIcon(Bubble &bubble, const Item &item);
    void press(size_t slot, bool secondary);
    void hover(size_t slot, bool hovered);
    void showTooltip();
    void hideTooltip();
    bool onLeft() const;

    ShellContext &context_;
    std::unique_ptr<uiui::LinuxHost> host_;
    std::shared_ptr<uiui::View> root_;
    std::vector<Bubble> bubbles_;
    std::vector<Item> items_; // all parked windows
    size_t page_ = 0;
    bool enabled_ = true;

    std::unique_ptr<uiui::LinuxHost> tipHost_;
    std::shared_ptr<uiui::VisualEffectView> tipCard_;
    std::shared_ptr<uiui::View> tipVeil_;
    std::shared_ptr<uiui::Label> tipTitle_, tipHint_;
    uiui::wayland::Timer tipDelay_;
    int hoveredSlot_ = -1;

    DeferredCalls deferred_;
    int changedId_ = 0, eventId_ = 0, prefsId_ = 0, iconsId_ = 0;
};

} // namespace os_shell::core
