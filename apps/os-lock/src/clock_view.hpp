#pragma once

#include "view_helpers.hpp"

#include <array>
#include <string>

namespace os_lock {

// The date, and below it the time: the one large thing on the screen. Every digit has a cell of the same width, so
// that nothing moves when the time does, and the first stroke of both stands on the view's left edge.
class ClockView final : public uiui::View {
public:
    static constexpr double kWidth = 360, kHeight = 152;      // of both
    static constexpr double kTime = 32;                       // where the time's line begins
    static constexpr double kTimeWidth = 288;                 // room for any time

    ClockView();
    void assemble();
    void setTime(const std::string &date, const std::string &time);
    const std::string &date() const { return date_->text(); }
    const std::string &time() const { return time_; }
    // Where the ink of the time begins and ends, and the width of a digit's cell
    struct Metrics {
        double start = 0, end = 0, cell = 0;
    };
    Metrics metrics();

protected:
    void layoutSubviews() override;

private:
    void measure(double scale);

    std::shared_ptr<Caption> date_ = makeView<Caption>(type::group, onjeom::ink);
    std::array<std::shared_ptr<uiui::Label>, 5> marks_; // HH:MM
    std::string time_;
    double scale_ = 0, cell_ = 0, colon_ = 0, colonRise_ = 0;
};

} // namespace os_lock
