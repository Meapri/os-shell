// The small views both agent panels are made of. All colors are ShellPalette's, solid and never vibrant, and
// follow the appearance by themselves.
#pragma once

#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Text/Font/Font.h"
#include "UiUi/Views/Control/Control.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"

#include <functional>
#include <memory>
#include <string>

namespace os_shell::agent {

namespace ink {
const uiui::Color &primary();
const uiui::Color &secondary();
const uiui::Color &muted();
const uiui::Color &subtle(); // a fill
const uiui::Color &hover();  // a stronger fill
const uiui::Color &hairline();
const uiui::Color &accent();
const uiui::Color &green();
const uiui::Color &amber();
const uiui::Color &red();
const uiui::Color &well(); // below a badge, which may lie on another fill
const uiui::Color &veil(); // between a sheet's glass and its text
} // namespace ink

uiui::Font font(double size, uiui::FontWeight weight = uiui::FontWeight::Regular);
uiui::Font monospacedFont(double size);

std::shared_ptr<const uiui::Image>
symbol(const char *name, double size, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);

std::shared_ptr<uiui::Label> makeLabel(uiui::Font font, const uiui::Color &color, std::string text = {});
std::shared_ptr<uiui::View> makeFill(const uiui::Color &color, double radius = 0);
// The width the text takes on one line, a whole number of points.
double textWidth(const uiui::Label &label);
// Places a view on whole pixels, so text and symbols stay sharp at 1.5x.
void place(uiui::View &view, ipr::Rect frame);
void round(uiui::View &view, double radius);

// A control that lights up under the pointer.
class HoverControl : public uiui::Control {
    public:
    bool isHovered() const {
        return hovered_;
    }

    void onTap(std::function<void()> handler);

    protected:
    // For the factories: gestures hold their target weakly, so it must be shared already.
    void trackHover();
    virtual void appearanceDidChange() = 0;

    void stateDidChange() override {
        Control::stateDidChange();
        appearanceDidChange();
    }

    private:
    void hoverChanged(uiui::HoverGestureRecognizer &recognizer);

    bool hovered_ = false;
};

// A capsule with a symbol, a title or both: buttons, toggles and badges.
class Chip final : public HoverControl {
    public:
    enum class Style {
        Subtle,      // a quiet fill
        Ghost,       // a fill only under the pointer
        Accent,      // the one main action
        Destructive, // a red symbol on a red tint
        Toggle,      // accent while selected
        Badge,       // not a button
    };

    static std::shared_ptr<Chip> create(Style style, std::string title, const char *symbolName = nullptr);

    void setTitle(const std::string &title);
    void setSymbol(const char *name);
    void setSymbolColor(const uiui::Color &color);
    void setFontSize(double size);
    // Of a full-width chip; centered otherwise.
    void setLeadingAligned(bool leading);

    double fittingWidth() const;

    protected:
    void layoutSubviews() override;
    void appearanceDidChange() override;

    private:
    Style style_ = Style::Subtle;
    const char *symbolName_ = nullptr;
    double fontSize_ = 13;
    bool leading_ = false;
    std::optional<uiui::Color> symbolColor_;
    std::shared_ptr<uiui::Label> label_;
    std::shared_ptr<uiui::ImageView> icon_;
};

// A round status light.
class StatusDot final : public uiui::View {
    public:
    static constexpr double kSize = 8;
    static std::shared_ptr<StatusDot> create();
    void setColor(const uiui::Color &color);
};

// The color a task's status has everywhere.
const uiui::Color &statusColor(const std::string &status);

} // namespace os_shell::agent
