#include "clock_view.hpp"

namespace os_lock {

ClockView::ClockView() {
    setUserInteractionEnabled(false);
}

void ClockView::assemble() {
    addSubview(date_);
    addSubview(numerals_);
}

void ClockView::setTime(const std::string &date, const std::string &time) {
    date_->setText(date);
    if (time_ == time) return;
    time_ = time;
    uiui::Label line;
    line.setFont(font_);
    line.setText(time_);
    size_ = line.sizeThatFits({kWidth * 2, kHeight * 2});
    numerals_->setDiscs(traceWriting(time_, font_, size_));
    setNeedsLayout();
}

void ClockView::layoutSubviews() {
    const double width = bounds().size.width;
    date_->setFrame({0, 0, width, kDate});
    numerals_->setFrame({(width - size_.width) / 2, kTime + kCap - font_.ascender(), size_.width, size_.height});
}

} // namespace os_lock
