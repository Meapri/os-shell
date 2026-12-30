#include "status_pills.hpp"

#include <cmath>

namespace os_lock {
namespace {

constexpr double kPadding = 13, kIcon = 20, kGap = 9;

std::string batterySymbol(const os_services::BatteryState &battery) {
    if (battery.charging()) return "bolt.fill";
    const int percent = battery.percent;
    return percent > 85 ? "battery.100" : percent > 60 ? "battery.75" : percent > 35 ? "battery.50" : percent > 10 ? "battery.25" : "battery.0";
}

ipr::Rect column(double x, double width) {
    return {x, 0, width, StatusPills::kHeight};
}

} // namespace

StatusPills::StatusPills() {
    setUserInteractionEnabled(false);
    wifi_ = makeView<SymbolView>("wifi", 15, ink(ShellPalette::inkPrimary), uiui::ImageSymbolWeight::Semibold);
    battery_ = makeView<SymbolView>("battery.100", 17, ink(ShellPalette::inkPrimary));
    percent_ = makeLabel(13, uiui::FontWeight::Semibold, ShellPalette::inkPrimary);
    capsIcon_ = makeView<SymbolView>("textformat", 14, ink(ShellPalette::amber), uiui::ImageSymbolWeight::Semibold);
    capsLabel_ = makeLabel(13, uiui::FontWeight::Semibold, ShellPalette::amber);
    capsLabel_->setText("Caps Lock");
    for (const auto &view : std::initializer_list<std::shared_ptr<uiui::View>>{wifi_, battery_, percent_}) {
        status_->contentView()->addSubview(view);
    }
    const auto tint = std::make_shared<uiui::View>();
    tint->setBackgroundColor(ink([](bool light) { return light ? uiui::Color(1, 0.72f, 0.2f, 0.20f) : uiui::Color(1, 0.62f, 0.04f, 0.16f); }));
    tint->layer()->setCornerRadius(kHeight / 2);
    const double capsWidth = kPadding + kIcon + 6 + std::ceil(capsLabel_->intrinsicContentSize().width) + kPadding;
    tint->setFrame({0, 0, capsWidth, kHeight});
    caps_->setBounds({0, 0, capsWidth, kHeight});
    caps_->contentView()->addSubview(tint);
    caps_->contentView()->addSubview(capsIcon_);
    caps_->contentView()->addSubview(capsLabel_);
    caps_->setAlpha(0);
}

void StatusPills::assemble() {
    addSubview(status_);
    addSubview(caps_);
}

void StatusPills::setNetwork(const os_services::NetworkState &network) {
    const std::string symbol = network.wifiEnabled && !network.ssid.empty() ? "wifi" : "wifi.slash";
    if (symbol == wifiSymbol_) return;
    wifiSymbol_ = symbol;
    wifi_->setSymbol(symbol, 15);
}

void StatusPills::setBattery(const os_services::BatteryState &battery) {
    const std::string symbol = battery.available ? batterySymbol(battery) : "";
    const std::string percent = battery.available ? std::to_string(battery.percent) + "%" : "";
    if (symbol != batterySymbol_) {
        batterySymbol_ = symbol;
        battery_->setSymbol(symbol, symbol == "bolt.fill" ? 13 : 17);
    }
    if (percent != percent_->text()) {
        percent_->setText(percent);
        setNeedsLayout();
    }
}

void StatusPills::setCapsLock(bool on) {
    if (on == capsOn_) return;
    capsOn_ = on;
    if (on && caps_->alpha() == 0) {
        uiui::View::performWithoutAnimation([this] { caps_->setTransform(ipr::Transform3D::scale(0.8, 0.8)); });
    }
    const uiui::AnimationOptions options(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
    uiui::View::animateSpring(0.35, on ? 0.25 : 0, 0, 0, options, [&] {
        caps_->setAlpha(on ? 1 : 0);
        caps_->setTransform(on ? ipr::Transform3D() : ipr::Transform3D::scale(0.8, 0.8));
    });
}

void StatusPills::layoutSubviews() {
    double x = kPadding;
    wifi_->setBox(column(x, kIcon));
    x += kIcon;
    if (!percent_->text().empty()) {
        x += kGap;
        const double icon = batterySymbol_ == "bolt.fill" ? 13 : 24;
        battery_->setBox(column(x, icon));
        x += icon + 5;
        const double width = std::ceil(percent_->intrinsicContentSize().width) + 1;
        percent_->setFrame(snapped(column(x, width), *this));
        x += width;
    }
    const double width = x + kPadding, right = bounds().size.width;
    status_->setFrame(snapped({right - width, 0, width, kHeight}, *this));
    const auto caps = caps_->bounds().size;
    // Not its frame: it may be scaled just now
    caps_->setCenter({right - width - 8 - caps.width / 2, kHeight / 2});
    capsIcon_->setBox(column(kPadding, kIcon));
    capsLabel_->setFrame(snapped(column(kPadding + kIcon + 6, caps.width - 2 * kPadding - kIcon - 4), *this));
}

} // namespace os_lock
