// White ink on the shell's glass gets a soft dark shadow: dark glass over bright flowers is hardly darker than they are. Black ink
// has none, it would only look dirty. Whether ink is white is asked of its color, so it follows the glass it is on.
#pragma once

#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/Switch/Switch.h"

#include <memory>
#include <utility>

namespace os_shell {

inline constexpr float kInkShadowOpacity = .34f;
inline constexpr double kInkShadowRadius = 2, kInkShadowOffset = 1; // of a Gaussian: it reaches about 4 points

inline bool isWhiteInk(const uiui::Color &color, const uiui::TraitCollection &traits) {
    if (traits.userInterfaceStyle != uiui::UserInterfaceStyle::Dark) return false; // there it lies on a dark plate
    const auto ink = color.components(traits);
    return ink.alpha > .3f && ink.red > .8f && ink.green > .8f && ink.blue > .8f;
}

inline void setInkShadow(uiui::View &view, bool on) {
    const auto &layer = view.layer();
    const float opacity = on ? kInkShadowOpacity : 0;
    if (layer->shadowOpacity() == opacity) return;
    layer->setShadowColor({0, 0, 0, 1});
    layer->setShadowRadius(kInkShadowRadius);
    layer->setShadowOffset({0, kInkShadowOffset});
    layer->setShadowOpacity(opacity);
}

inline void shadeInk(uiui::Label &label, const uiui::TraitCollection &traits) { setInkShadow(label, isWhiteInk(label.textColor(), traits)); }

// A picture is not ink, only what takes the tint is
inline void shadeInk(uiui::ImageView &view, const uiui::TraitCollection &traits) {
    const auto &image = view.image();
    const bool ink = image && (image->isSymbolImage() ? image->renderingMode() != uiui::ImageRenderingMode::AlwaysOriginal
                                                      : image->renderingMode() == uiui::ImageRenderingMode::AlwaysTemplate);
    setInkShadow(view, ink && isWhiteInk(view.tintColor(), traits));
}

template <class View> void shadeInk(View &view) { shadeInk(view, view.traitCollection()); }

// The labels and signs that a control of UiUi has made for itself. They hear of new traits after the control does.
inline void shadeInkIn(uiui::View &control, const uiui::TraitCollection &traits) {
    for (const auto &child : control.allSubviews()) {
        if (auto *label = dynamic_cast<uiui::Label *>(child.get())) shadeInk(*label, traits);
        else if (auto *image = dynamic_cast<uiui::ImageView *>(child.get())) shadeInk(*image, traits);
        else shadeInkIn(*child, traits);
    }
}
inline void shadeInkIn(uiui::View &control) { shadeInkIn(control, control.traitCollection()); }

// A label or an image view that keeps its shadow right by itself
template <class Base> class Inked : public Base {
public:
    using Base::Base;

protected:
    void layoutSubviews() override {
        Base::layoutSubviews();
        shadeInk(*this);
    }
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        Base::traitCollectionDidChange(previous);
        shadeInk(*this);
    }
    void tintColorDidChange() override {
        Base::tintColorDidChange();
        shadeInk(*this);
    }
};
using InkLabel = Inked<uiui::Label>;
using InkImageView = Inked<uiui::ImageView>;

// The same for a control: its parts are there after its layout
template <class Base> class InkedControl : public Base {
public:
    using Base::Base;

protected:
    void layoutSubviews() override {
        Base::layoutSubviews();
        shadeInkIn(*this);
    }
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        Base::traitCollectionDidChange(previous);
        shadeInkIn(*this);
    }
};

// The same for a control that cannot be derived from: a child of it that hears of the traits
class InkWatch final : public uiui::View {
public:
    static void on(uiui::View &control) {
        const auto watch = std::make_shared<InkWatch>();
        watch->setHidden(true);
        control.addSubview(watch);
    }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        shade();
    }
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        shade();
    }

private:
    void shade() {
        if (const auto control = superview()) shadeInkIn(*control);
    }
};

// What the empty part of a switch, a slider or a line is made of: on dark glass over something bright the light grey that UiUi has
// for it cannot be told from the glass.
inline uiui::Color rail(uiui::Color onLightGlass) {
    return uiui::Color::dynamic([light = std::move(onLightGlass)](const uiui::TraitCollection &traits) {
        return traits.userInterfaceStyle == uiui::UserInterfaceStyle::Dark ? uiui::Color(0, 0, 0, .22f) : light;
    });
}

// A switch cannot be told the color of its empty part, but it is as large as that and draws it over its background
inline void layRail(uiui::Switch &control, double height) {
    control.setBackgroundColor(rail(uiui::Color::clear()));
    control.layer()->setCornerRadius(height / 2);
}

} // namespace os_shell
