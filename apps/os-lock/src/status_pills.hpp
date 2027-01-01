// Top right: Wi-Fi and battery on glass, with a second, amber pill beside them while Caps Lock is on.
#pragma once

#include "os_services/system_control_service.hpp"
#include "view_helpers.hpp"

namespace os_lock {

class StatusPills final : public uiui::View {
public:
    static constexpr double kHeight = 28;

    StatusPills();
    void assemble();
    void setNetwork(const os_services::NetworkState &network);
    void setBattery(const os_services::BatteryState &battery);
    void setCapsLock(bool on);

protected:
    // Right-aligned in its bounds
    void layoutSubviews() override;

private:
    std::shared_ptr<uiui::VisualEffectView> status_ = makeGlass(kHeight / 2), caps_ = makeGlass(kHeight / 2);
    std::shared_ptr<SymbolView> wifi_, battery_, capsIcon_;
    std::shared_ptr<uiui::Label> percent_, capsLabel_;
    std::string wifiSymbol_, batterySymbol_;
    bool capsOn_ = false;
};

} // namespace os_lock
