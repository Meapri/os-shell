// The date, and under it the time in digits of glass.
#pragma once

#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace os_lock {

// Premultiplied BGRA8, tightly packed. Every digit takes the same width, so the time does not shift as it
// passes. Exposed for tests.
struct ClockPicture {
    int width = 0, height = 0;
    std::vector<uint8_t> pixels;
};
ClockPicture renderClock(const std::string &time, double pointSize, double scale, bool light);

class ClockView final : public uiui::View {
public:
    static constexpr double kHeight = 168;

    ClockView();
    void assemble();
    void setTime(const std::string &date, const std::string &time);
    const std::string &date() const { return date_->text(); }
    const std::string &time() const { return time_; }

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    std::shared_ptr<uiui::Label> date_;
    std::shared_ptr<uiui::ImageView> digits_ = std::make_shared<uiui::ImageView>();
    std::string time_, drawnTime_;
    double drawnScale_ = 0;
    bool drawnLight_ = false;
};

} // namespace os_lock
