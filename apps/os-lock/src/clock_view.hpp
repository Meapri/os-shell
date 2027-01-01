// The date, and under it the time in glass.
#pragma once

#include "UiUi/Views/Label/Label.h"

#include <memory>
#include <optional>
#include <string>

namespace os_lock {

class ClockView final : public uiui::View {
public:
    static constexpr double kHeight = 168;

    ClockView();
    ~ClockView() override;
    void assemble();
    void setTime(const std::string &date, const std::string &time);
    void setMoving(bool moving); // it is drawn faster then, without the light of the pointer
    void setPointer(ipr::Point at); // in this view: the light on the glass follows it
    const std::string &date() const { return date_->text(); }
    const std::string &time() const { return time_; }

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    struct Digits;
    void follow();
    std::shared_ptr<uiui::Label> date_;
    std::shared_ptr<uiui::View> glass_, rim_;
    std::unique_ptr<Digits> digits_;
    std::string time_, drawnTime_;
    double drawnScale_ = 0;
    std::optional<ipr::Point> pointer_;
    bool moving_ = false;
};

} // namespace os_lock
