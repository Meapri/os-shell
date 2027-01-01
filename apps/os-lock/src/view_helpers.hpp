#pragma once

#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "os_shell/ink.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace os_lock {

// The shell's own tones (os_shell::core::tone, menus::tone): black on light glass, and white on dark glass and straight on the
// shaded wallpaper. One object per color, since views compare dynamic ones by identity.
namespace ShellPalette {
inline uiui::Color onGlass(uiui::Color light, uiui::Color dark) {
    return uiui::Color::dynamic([light = std::move(light), dark = std::move(dark)](const uiui::TraitCollection &traits) {
        return traits.userInterfaceStyle == uiui::UserInterfaceStyle::Dark ? dark : light;
    });
}
inline uiui::Color ink(float onLight, float onDark) { return onGlass(uiui::Color(0, 0, 0, onLight), uiui::Color(1, 1, 1, onDark)); }

inline const uiui::Color primary = ink(0.70f, 1), secondary = ink(0.70f, 0.86f);
inline const uiui::Color faint = ink(0.08f, 0.06f), pressed = ink(0.16f, 0.18f);
// A filled button, the same under the pointer and pressed, and the sign on it
inline const uiui::Color solid = ink(0.70f, 0.70f), solidHovered = ink(0.78f, 0.80f), solidPressed = ink(0.58f, 0.55f);
inline const uiui::Color paper = onGlass(uiui::Color(0.96f, 0.96f, 0.96f), uiui::Color(0.07f, 0.07f, 0.07f));
// Caps Lock: amber writing cannot be read on light glass, so there the glass has the color
inline const uiui::Color warning = onGlass(uiui::Color(0, 0, 0, 0.70f), uiui::Color(1.0f, 0.87f, 0.58f));
inline const uiui::Color warningFill = onGlass(uiui::Color(1, 0.62f, 0.04f, 0.40f), uiui::Color(1, 0.62f, 0.04f, 0.05f));
} // namespace ShellPalette

// On glass: white ink has the shell's soft shadow there, black ink has none
std::shared_ptr<uiui::Label> makeLabel(double pointSize, uiui::FontWeight weight, uiui::Color color,
                                       uiui::TextAlignment alignment = uiui::TextAlignment::Left);
// Straight on the wallpaper, which may be as bright as the writing: with a deeper shadow than on glass
std::shared_ptr<uiui::Label> makeWallpaperLabel(double pointSize, uiui::FontWeight weight, uiui::Color color);

// Without it UiUi only tells of the pointer where it draws it itself
class HoverRecognizer final : public uiui::HoverGestureRecognizer {
public:
    bool wantsHoverEventsWhilePointerIsLocked() const override { return true; }
};

// A rounded view that knows whether the pointer is over it, and takes clicks of both buttons.
class PressableView final : public uiui::View {
public:
    static std::shared_ptr<PressableView> create(double cornerRadius);

    // Set before the first event. A handler may change this view, but must not remove it: post that.
    std::function<void()> onPrimary, onSecondary;
    std::function<void(bool hovered)> onHover;

    struct Fill {
        uiui::Color rest = uiui::Color::clear();
        uiui::Color hovered = uiui::Color::clear();
        uiui::Color pressed = uiui::Color::clear();
    };
    void setFill(Fill fill);
    bool isHovered() const { return hovered_; }
    // Forgets the pointer, for a view that disappears under it
    void resetInteraction();

    void touchesBegan(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesMoved(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesEnded(const uiui::Touches &touches, const uiui::Event &event) override;
    void touchesCancelled(const uiui::Touches &touches, const uiui::Event &event) override;

private:
    void hoverDidChange(uiui::HoverGestureRecognizer &recognizer);
    void updateFill();

    Fill fill_;
    bool hovered_ = false, pressed_ = false, inside_ = false;
    uiui::EventButtonMask button_ = uiui::EventButtonMask::None;
};

// A view can take subviews only once something shares ownership of it, which is after its constructor.
template <typename View, typename... Arguments> std::shared_ptr<View> makeView(Arguments &&...arguments) {
    auto view = std::make_shared<View>(std::forward<Arguments>(arguments)...);
    view->assemble();
    return view;
}

// An SF symbol in one color, centered in a box on whole pixels. It is drawn again when the display scale changes, and may be
// made before there is a display: the controller exists before its host does.
class SymbolView final : public os_shell::InkImageView {
public:
    SymbolView(std::string name, double pointSize, uiui::Color color,
               uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);
    void assemble();
    void setSymbol(std::string name, double pointSize);
    void setBox(ipr::Rect box);

protected:
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    void resolve();
    void place();
    std::string name_;
    ipr::Rect box_{};
    uiui::Color color_;
    double pointSize_, scale_ = 0;
    uiui::ImageSymbolWeight weight_;
};

// Makes UiUi's Regular glass that of the shell. Before the first glass of the process.
void useShellGlass();

// How dense the desktop's glass is, 0 clear to 1 tinted: the number os-settings keeps in ~/.local/state/glass-tint and
// lumen-glass follows too. 0.5 for anything that is not a plain decimal; what is out of range goes to the nearest end.
double parseGlassTint(std::string_view text);
// The same for all the glass of this process, which then lives on with it. Once, before the first glass.
void followGlassTint();

// The same glass as the shell's, drawn by UiUi: it lies over the wallpaper of the same scene. Light or dark as its traits are
// (LockScreenView::setLightGlass), and the ink on it with it.
std::shared_ptr<uiui::VisualEffectView> makeGlass(double radius);

// A photo as a circle of `diameter` points: its middle, drawn for the very pixels it is shown on, with a smooth
// edge. A corner radius would cut it in steps.
std::shared_ptr<const uiui::Image> roundPhoto(std::shared_ptr<const uiui::Image> photo, double diameter, double displayScale);

void addSoftShadow(uiui::View &view, double radius, double offset, float opacity);

// From where it is on screen now
void fade(const std::shared_ptr<uiui::View> &view, double alpha, double duration);

// Whole device pixels, so text and hairlines stay sharp
ipr::Rect snapped(ipr::Rect rect, const uiui::View &view);

} // namespace os_lock
