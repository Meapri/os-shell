#include "status_pills.hpp"

#include <algorithm>
#include <cmath>

namespace os_lock {

void StatusPills::assemble() {
    setUserInteractionEnabled(false);
    for (const std::shared_ptr<uiui::View> &view : std::initializer_list<std::shared_ptr<uiui::View>>{language_, wifi_, percent_, battery_}) {
        addSubview(view);
    }
    setInputMode(ImeWatch::Mode::None);
    setNetwork({});
    setBattery({});
}

void StatusPills::setInputMode(ImeWatch::Mode mode) {
    language_->setHidden(mode == ImeWatch::Mode::None);
    language_->setText(mode == ImeWatch::Mode::Hangul ? "한" : "A");
}

void StatusPills::setNetwork(const os_services::NetworkState &network) {
    wifi_->setHidden(!network.available);
    if (network.available) wifi_->setSymbol(network.wifiEnabled && !network.ssid.empty() ? "wifi" : "wifi.slash");
    setNeedsLayout();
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

// From the right; what is not there leaves no gap
void StatusPills::layoutSubviews() {
    const double h = bounds().size.height;
    double x = bounds().size.width;
    const auto put = [&](uiui::View &view, double width, double gap) {
        if (view.isHidden()) return;
        x -= width;
        view.setFrame(snapped({x, 0, width, h}, *this));
        x -= gap;
    };
    put(*battery_, 28, 4);
    put(*percent_, std::ceil(percent_->intrinsicContentSize().width) + 1, 17);
    put(*wifi_, 20, 10);
    put(*language_, 18, 0);
}

} // namespace os_lock
