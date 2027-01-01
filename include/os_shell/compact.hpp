// uiui's switch and slider for a pointer. UiUi makes them for a finger, 63x28 and with a knob of 37x24 whatever their
// frame. At two thirds of that they are 42 wide and keep a knob of 16, and on a screen of 1.5 each of their own points
// is one pixel.
#pragma once

#include "UiUi/Views/Slider/Slider.h"
#include "UiUi/Views/Switch/Switch.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace os_shell {

inline constexpr double kCompact = 2 / 3.;

class CompactSwitch final : public uiui::Switch {
public:
    static constexpr double kWidth = 63 * kCompact, kHeight = 28 * kCompact;

    // Its right end and its middle, on whole pixels of a screen of 1.5
    static ipr::Rect frame(double right, double middle) {
        return {right - kWidth, std::floor((middle - kHeight / 2) * 1.5 + .01) / 1.5, kWidth, kHeight};
    }

    ipr::Size sizeThatFits(ipr::Size) const override { return {kWidth, kHeight}; }

    // It answers a little around itself, as tall as a button
    std::shared_ptr<uiui::View> hitTest(ipr::Point point) override {
        constexpr double reach = 6;
        const auto size = bounds().size;
        if (point.x >= -reach && point.y >= -reach && point.x < size.width + reach && point.y < size.height + reach)
            point = {std::clamp(point.x, 0., size.width - 1), std::clamp(point.y, 0., size.height - 1)};
        return Switch::hitTest(point);
    }

protected:
    // UiUi keeps the one view that draws it at its own size in the middle
    void layoutSubviews() override {
        View::performWithoutAnimation([this] {
            if (!subviews().empty()) subviews().front()->setTransform(ipr::Transform3D::identity);
            Switch::layoutSubviews();
            subviews().front()->setTransform(ipr::Transform3D::scale(kCompact, kCompact));
        });
    }
};

// The frame is what is seen. In its own coordinates, where touches and thumbs are measured, it is larger.
class CompactSlider : public uiui::Slider {
public:
    void setFrame(ipr::Rect frame) override {
        if (frame == frame_) return;
        frame_ = frame;
        const ipr::Size size{frame.size.width / kCompact, frame.size.height / kCompact};
        setTransform(ipr::Transform3D::identity);
        Slider::setFrame({frame.origin.x + (frame.size.width - size.width) / 2,
                          frame.origin.y + (frame.size.height - size.height) / 2, size.width, size.height});
        setTransform(ipr::Transform3D::scale(kCompact, kCompact));
    }

private:
    ipr::Rect frame_;
};

} // namespace os_shell
