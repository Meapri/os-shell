// The date, and under it the time in iOS 26 Solid (translucent frosted vibrant) style.
#pragma once

#include "clock_shape.hpp"

#include "Scene/BackdropLayer.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"

#include <memory>
#include <string>

namespace os_lock {

class ClockView final : public uiui::View {
public:
    static constexpr double kHeight = 168;

    ClockView();
    ~ClockView() override;
    void assemble();
    void setTime(const std::string &date, const std::string &time);
    void setMoving(bool) {}
    void setPointer(ipr::Point) {}
    const std::string &date() const { return date_->text(); }
    const std::string &time() const { return time_; }

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    std::shared_ptr<uiui::View> vibrantHost_;
    std::shared_ptr<ipr::BackdropLayer> backdrop_;
    std::shared_ptr<uiui::View> maskView_;
    std::shared_ptr<uiui::Label> date_;
    std::shared_ptr<uiui::ImageView> digits_;
    std::string time_, drawnTime_, layoutTime_;
    ClockSolidLayout cachedLayout_;
    double drawnScale_ = 0;
};

} // namespace os_lock
