#pragma once

#include "glass_writing.hpp"
#include "view_helpers.hpp"

#include <string>

namespace os_lock {

// The date, and right below it the time in clear glass, both on the middle line
class ClockView final : public uiui::View {
public:
    static constexpr double kSize = 168;
    static constexpr double kDate = 30, kCap = kSize * .727;  // heights: the date's line, a numeral
    static constexpr double kTime = 46;                       // where the numerals begin
    static constexpr double kWidth = 640, kHeight = kTime + kCap;

    ClockView();
    void assemble();
    void setTime(const std::string &date, const std::string &time);
    const std::string &date() const { return date_->text(); }
    const std::string &time() const { return time_; }

protected:
    void layoutSubviews() override;

private:
    std::shared_ptr<Caption> date_ = makeView<Caption>(Surface::Wallpaper, 22, uiui::FontWeight::Semibold);
    std::shared_ptr<GlassWriting> numerals_ = makeView<GlassWriting>();
    const uiui::Font font_ = uiui::Font::systemFont(kSize, uiui::FontWeight::Medium);
    std::string time_;
    ipr::Size size_; // of the time's own line
};

} // namespace os_lock
