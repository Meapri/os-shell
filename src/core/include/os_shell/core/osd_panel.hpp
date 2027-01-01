// The volume and brightness pill at the bottom of the focused output. Click-through, gone after 1.6 seconds,
// and without any video memory while it is.
#pragma once

#include "UiUi/Views/Slider/Slider.h"
#include "os_shell/core/ui_helpers.hpp"

#include <string>

namespace os_shell::core {

class OsdPanel final : public PanelInterface {
public:
    static constexpr double kDefaultDuration = 1.6;
    static constexpr int kWidth = 228, kHeight = 40;

    // From the bottom of the screen: one gap above the bar, whether that is hidden or not
    static int bottomMargin(const os_services::BarPrefs &bar) {
        return kScreenMargin + (bar.edge == "bottom" ? kBarHeight + kGlassGap : 0);
    }

    explicit OsdPanel(ShellContext &context);
    ~OsdPanel() override;

    // `value` is 0 to 1. The signature of ShellActions::showOsd.
    void showOsd(const std::string &symbol, const std::string &label, double value, bool muted);
    // Seconds until it fades; 0 keeps it on screen.
    void setDuration(double seconds) { duration_ = seconds; }

    void setAppearance(bool lightMode) override;
    // Showing repeats the last value.
    void setVisible(bool visible) override;
    bool isVisible() const override;
    void shutdown() override;

    uiui::LinuxHost *host() const { return host_.get(); }
    uint64_t retiredFrames() const { return retiredFrames_; }

private:
    void ensureHost();
    void reveal();
    void dismiss();

    ShellContext &context_;
    std::unique_ptr<uiui::LinuxHost> host_;
    std::shared_ptr<GlassCard> card_;
    std::shared_ptr<uiui::ImageView> icon_;
    std::shared_ptr<uiui::Label> title_, readout_;
    std::shared_ptr<uiui::Slider> level_;
    uiui::wayland::Timer timer_;
    std::string symbol_ = "speaker.wave.2.fill";
    std::string lastLabel_ = "음량";
    double lastValue_ = 0;
    bool lastMuted_ = false;
    double duration_ = kDefaultDuration;
    uint64_t retiredFrames_ = 0;
    bool light_ = true;
    bool leaving_ = false;
    bool shutDown_ = false;
};

} // namespace os_shell::core
