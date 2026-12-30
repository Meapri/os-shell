// The volume and brightness pill at the bottom of the focused output. Click-through, gone after 1.6 seconds,
// and without any video memory while it is.
#pragma once

#include "UiUi/Views/ProgressView/ProgressView.h"
#include "os_shell/core/ui_helpers.hpp"

#include <string>

namespace os_shell::core {

class OsdPanel final : public PanelInterface {
public:
    static constexpr double kDefaultDuration = 1.6;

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

private:
    void reveal();
    void dismiss();

    ShellContext &context_;
    std::unique_ptr<uiui::LinuxHost> host_;
    std::shared_ptr<uiui::VisualEffectView> card_;
    std::shared_ptr<uiui::ImageView> icon_;
    std::shared_ptr<uiui::Label> title_, readout_;
    std::shared_ptr<uiui::ProgressView> bar_;
    uiui::wayland::Timer timer_;
    std::string symbol_ = "speaker.wave.2.fill";
    double duration_ = kDefaultDuration;
    bool leaving_ = false;
};

} // namespace os_shell::core
