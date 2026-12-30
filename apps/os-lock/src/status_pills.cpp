#include "status_pills.hpp"

#include <algorithm>

namespace os_lock {

void StatusPills::assemble() {
    setUserInteractionEnabled(false);
    percent_->setTextAlignment(uiui::TextAlignment::Right);
    addSubview(wifi_);
    addSubview(percent_);
    addSubview(battery_);
    setNetwork({});
    setBattery({});
}

void StatusPills::setNetwork(const os_services::NetworkState &network) {
    wifi_->setHidden(!network.available);
    if (network.available) wifi_->setSymbol(network.wifiEnabled && !network.ssid.empty() ? "wifi" : "wifi.slash");
}

void StatusPills::setBattery(const os_services::BatteryState &battery) {
    battery_->setHidden(!battery.available);
    percent_->setHidden(!battery.available);
    if (battery.available) {
        const int amount = std::clamp(battery.percent, 0, 100);
        percent_->setText(std::to_string(amount) + "%");
        battery_->setSymbol(battery.charging() ? "battery.100.bolt" : "battery." + std::to_string((amount + 12) / 25 * 25));
    }
    setNeedsLayout();
}

void StatusPills::layoutSubviews() {
    const auto [w, h] = bounds().size;
    battery_->setFrame(snapped({w - 28, 0, 28, h}, *this));
    // Room for 100 %, so that the network's symbol stands still
    percent_->setFrame(snapped({w - 28 - 4 - 44, 0, 44, h}, *this));
    wifi_->setFrame(snapped({battery_->isHidden() ? w - 24 : w - 28 - 4 - 44 - 8 - 24, 0, 24, h}, *this));
}

} // namespace os_lock
