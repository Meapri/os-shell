#pragma once

#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace os_lock {

// The tones of the shell's panels (os_shell::core::tone): translucent, and without a hue. Black ink on light glass is never
// opaque. What lies on the bare wallpaper has no glass to lighten the ground, and needs a little more of it.
struct ShellPalette {
    static uiui::Color grey(float white, float alpha) { return uiui::Color(white, white, white, alpha); }

    static uiui::Color inkPrimary(bool light) { return light ? grey(0, 0.70f) : grey(1, 1); }
    static uiui::Color inkSecondary(bool light) { return light ? grey(0, 0.70f) : grey(1, 0.86f); }
    static uiui::Color wallpaperPrimary(bool light) { return light ? grey(0, 0.80f) : grey(1, 1); }
    static uiui::Color wallpaperSecondary(bool light) { return light ? grey(0, 0.80f) : grey(1, 0.86f); }
    static uiui::Color faint(bool light) { return light ? grey(0, 0.08f) : grey(1, 0.06f); }
    static uiui::Color pressed(bool light) { return light ? grey(0, 0.16f) : grey(1, 0.18f); }
    // A filled button, and the sign on it
    static uiui::Color solid(bool light) { return grey(light ? 0 : 1, 0.70f); }
    static uiui::Color paper(bool light) { return light ? grey(0.96f, 1) : grey(0.07f, 1); }
    static uiui::Color amber(bool light) {
        return light ? uiui::Color(0.851f, 0.467f, 0.024f, 1.0f)
                     : uiui::Color(1.0f, 0.624f, 0.039f, 1.0f);
    }
    static uiui::Color red(bool light) {
        return light ? uiui::Color(0.863f, 0.149f, 0.149f, 1.0f)
                     : uiui::Color(1.0f, 0.271f, 0.227f, 1.0f);
    }
};

// One of these colors, following light and dark. It is a fixed color in each and never vibrant.
uiui::Color ink(uiui::Color (*color)(bool light));

std::shared_ptr<uiui::Label> makeLabel(double pointSize, uiui::FontWeight weight, uiui::Color (*color)(bool light),
                                       uiui::TextAlignment alignment = uiui::TextAlignment::Left);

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
class SymbolView final : public uiui::ImageView {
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

// UiUi's own refracting glass: it lies over the wallpaper of the same scene.
std::shared_ptr<uiui::VisualEffectView> makeGlass(double radius);

// Keeps text that lies directly on the wallpaper apart from the folds behind it
void addSoftShadow(uiui::View &view, double radius, double offset, float opacity);

// From where it is on screen now
void fade(const std::shared_ptr<uiui::View> &view, double alpha, double duration);

// Whole device pixels, so text and hairlines stay sharp
ipr::Rect snapped(ipr::Rect rect, const uiui::View &view);

} // namespace os_lock
