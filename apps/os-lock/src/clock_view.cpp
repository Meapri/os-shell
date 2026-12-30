#include "clock_view.hpp"

#include <algorithm>
#include <cmath>

namespace os_lock {

ClockView::ClockView() {
    setUserInteractionEnabled(false);
    for (auto &mark : marks_) {
        mark = std::make_shared<uiui::Label>();
        mark->setFont(typeface(type::clock));
        mark->setTextColor(tone(onjeom::ink));
        mark->setTextAlignment(uiui::TextAlignment::Center);
        mark->setLineBreakMode(uiui::LineBreakMode::Clipping);
        mark->setUserInteractionEnabled(false);
        mark->setShouldAdaptToMaterials(false);
    }
}

void ClockView::assemble() {
    addSubview(date_);
    for (const auto &mark : marks_) addSubview(mark);
}

void ClockView::setTime(const std::string &date, const std::string &time) {
    date_->setText(date);
    if (time_ == time || time.size() != marks_.size()) return;
    time_ = time;
    for (size_t index = 0; index < marks_.size(); ++index) marks_[index]->setText(time.substr(index, 1));
    setNeedsLayout();
}

void ClockView::measure(double scale) {
    if (scale == scale_) return;
    scale_ = scale;
    cell_ = 0;
    const auto advance = [&](const char *text) {
        uiui::Label probe;
        probe.setFont(typeface(type::clock));
        probe.setText(text);
        return probe.intrinsicContentSize().width;
    };
    for (char digit = '0'; digit <= '9'; ++digit) cell_ = std::max(cell_, advance(std::string(1, digit).c_str()));
    cell_ = std::ceil(cell_ * scale) / scale;
    colon_ = std::ceil(advance(":") * scale) / scale;
    // Type sets a colon for lower case. Between figures it belongs in their middle.
    const auto zero = inkExtent("0", type::clock, scale), dots = inkExtent(":", type::clock, scale);
    colonRise_ = std::round(((dots.top + dots.bottom) - (zero.top + zero.bottom)) / 2 * scale) / scale;
}

ClockView::Metrics ClockView::metrics() {
    layoutIfNeeded();
    if (time_.empty()) return {};
    const auto inset = [&](size_t index) { return inkExtent(time_.substr(index, 1), type::clock, scale_); };
    const auto slack = [&](size_t index) { return (cell_ - marks_[index]->intrinsicContentSize().width) / 2; };
    const auto left = [&](size_t index) { return marks_[index]->center().x - cell_ / 2 + slack(index); };
    return {left(0) + inset(0).left, left(4) + inset(4).right, cell_};
}

void ClockView::layoutSubviews() {
    measure(std::max(1., traitCollection().displayScale));
    date_->setFrame({0, 0, bounds().size.width, type::group.line});
    if (time_.empty()) return;
    const double slack = (cell_ - marks_[0]->intrinsicContentSize().width) / 2;
    double x = -std::round((slack + inkExtent(time_.substr(0, 1), type::clock, scale_).left) * scale_) / scale_;
    for (size_t index = 0; index < marks_.size(); ++index) {
        const bool colon = index == 2;
        marks_[index]->setFrame({x, kTime - (colon ? colonRise_ : 0), colon ? colon_ : cell_, type::clock.line});
        x += colon ? colon_ : cell_;
    }
}

} // namespace os_lock
