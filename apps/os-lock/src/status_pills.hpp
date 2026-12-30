#pragma once

#include "ime_watch.hpp"
#include "os_services/system_control_service.hpp"
#include "view_helpers.hpp"

namespace os_lock {

// The machine, as in a menu bar and right beside the power button: the input method, the network and the battery, as far as
// there are any. They lie on the wallpaper itself.
class StatusPills final : public uiui::View {
public:
    static constexpr double kWidth = 160, kHeight = 36;
    void assemble();
    void setInputMode(ImeWatch::Mode mode);
    void setNetwork(const os_services::NetworkState &network);
    void setBattery(const os_services::BatteryState &battery);

protected:
    void layoutSubviews() override;

private:
    std::shared_ptr<Caption> language_ = makeView<Caption>(Surface::Wallpaper, 14, uiui::FontWeight::Semibold);
    std::shared_ptr<Glyph> wifi_ = makeView<Glyph>("wifi", 15);
    std::shared_ptr<Caption> percent_ =
        makeView<Caption>(Surface::Wallpaper, 14, uiui::FontWeight::Semibold, uiui::TextAlignment::Right);
    std::shared_ptr<Glyph> battery_ = makeView<Glyph>("battery.100", 18);
};

} // namespace os_lock
