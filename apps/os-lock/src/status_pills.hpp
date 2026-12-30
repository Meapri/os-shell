#pragma once

#include "os_services/system_control_service.hpp"
#include "view_helpers.hpp"

namespace os_lock {

// The network and the battery, as far as this machine has them, right beside the power button
class StatusPills final : public uiui::View {
public:
    static constexpr double kWidth = 120, kHeight = 44;
    void assemble();
    void setNetwork(const os_services::NetworkState &network);
    void setBattery(const os_services::BatteryState &battery);

protected:
    void layoutSubviews() override;

private:
    std::shared_ptr<Glyph> wifi_ = makeView<Glyph>("wifi", 16, onjeom::ink);
    std::shared_ptr<Glyph> battery_ = makeView<Glyph>("battery.100", 18, onjeom::ink);
    std::shared_ptr<Caption> percent_ = makeView<Caption>(type::strong, onjeom::ink);
};

} // namespace os_lock
