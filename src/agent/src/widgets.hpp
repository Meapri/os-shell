// uiui's own components in the shell's greyscale. Nothing here draws: every pixel is a uiui component's, and the
// glass under it is the compositor's.
#pragma once

#include "UiUi/Controllers/ViewController.h"
#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/ScrollView/ScrollView.h"
#include "UiUi/Views/SegmentedControl/SegmentedControl.h"
#include "UiUi/Views/Switch/Switch.h"
#include "UiUiLinux/LinuxTextField.h"
#include "Scene/GradientLayer.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace os_shell::agent {

// Black on light glass and white on dark, whichever the backdrop asks for.
namespace ink {
uiui::Color primary(); // writing and signs
uiui::Color sub();     // what explains them
uiui::Color fill();    // what buttons, fields and the chosen row stand on
uiui::Color part();    // of a control: a switch's track, a page's dot
uiui::Color solid();   // the one filled button of a panel
uiui::Color paper();   // the sign on it
} // namespace ink

inline constexpr double kPad = 28;    // from the edge of the glass to what is on it
inline constexpr double kTop = 24;    // and from its top to the first row of controls
inline constexpr double kControl = 34;
inline constexpr double kAction = 38;
inline constexpr double kComposer = 44;
inline constexpr double kBleed = 8;   // what a clipping view leaves around its content for shadows

using LabelPtr = std::shared_ptr<uiui::Label>;
using ViewPtr = std::shared_ptr<uiui::View>;
using IconPtr = std::shared_ptr<uiui::ImageView>;
using ButtonPtr = std::shared_ptr<uiui::Button>;
using SpinnerPtr = std::shared_ptr<uiui::ActivityIndicatorView>;
using Action = std::function<void()>;

uiui::Font font(double size, uiui::FontWeight weight = uiui::FontWeight::Medium);
uiui::Font mono(double size, bool bold = false);

LabelPtr makeLabel(uiui::Font face, uiui::Color color = ink::primary(), std::string text = {});
// The height of a label in this width.
double heightOf(const LabelPtr &label, double width);

std::shared_ptr<const uiui::Image> symbol(std::string_view name, double size,
                                          uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);
IconPtr makeIcon(std::string_view name = {}, double size = 17);
// Puts a symbol of its own size in the middle of a box.
void placeIcon(const IconPtr &icon, ipr::Rect box);

// The faint shadow that tells a white fill from white glass.
void lift(uiui::View &view);

// Gray is the white fill, Filled the one call to action, Plain has no ground at all.
ButtonPtr makeButton(uiui::ButtonConfiguration::Style style, std::string title, std::string_view icon, double height,
                     Action action);
void setTitle(const ButtonPtr &button, const std::string &title);
void setIcon(const ButtonPtr &button, std::string_view icon, double height);

std::shared_ptr<uiui::LinuxTextField> makeField();
SpinnerPtr makeSpinner();
void setBusy(const SpinnerPtr &spinner, bool running);
std::shared_ptr<uiui::Switch> makeSwitch(std::function<void(bool)> changed);

// uiui's segmented control with the ink and the pill of everything else on the glass.
class Segments final : public uiui::SegmentedControl {
    public:
    static std::shared_ptr<Segments> create(std::function<void(size_t)> chosen);
    void setTitles(const std::vector<std::string> &titles);

    protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

    private:
    void soften();
};

// A scroll view without a bar or an edge effect over it, clipped to its own frame.
std::shared_ptr<uiui::ScrollView> makeScroll();

// What a scroll view is put into, so that its content fades out at an edge it goes on behind.
class Fade final : public uiui::View {
    public:
    static std::shared_ptr<Fade> around(std::shared_ptr<uiui::ScrollView> scroll);
    // After its content, its size or its place changed.
    void update();

    private:
    std::shared_ptr<uiui::ScrollView> scroll_;
    std::shared_ptr<ipr::GradientLayer> mask_;
    ipr::Size size_;
    bool above_ = false, below_ = false;
};

template <class T> std::shared_ptr<T> place(const ViewPtr &parent, std::shared_ptr<T> child, ipr::Rect frame = {}) {
    child->setFrame(frame);
    parent->addSubview(child);
    return child;
}

} // namespace os_shell::agent
