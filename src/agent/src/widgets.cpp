#include "widgets.hpp"
#include "os_shell/accent.hpp"
#include "os_shell/compact.hpp"
#include "os_shell/ink.hpp"

#include "UiUi/Views/LiquidLens/LiquidLensView.h"
#include "UiUi/Views/ScrollView/ScrollEdgeEffect.h"

#include <cmath>

namespace os_shell::agent {
using namespace uiui;
using Style = ButtonConfiguration::Style;

namespace {
constexpr double kScale = 1.5; // of the output symbols are drawn for
constexpr float kInk = .70f;   // of black: pure black is too hard on light glass

struct Tone {
    float white, alpha;
};

Color tone(Tone dark, Tone light) {
    return Color::dynamic([=](const TraitCollection &traits) {
        const auto &chosen = traits.userInterfaceStyle == UserInterfaceStyle::Dark ? dark : light;
        return Color::withWhite(chosen.white).withAlphaComponent(chosen.alpha);
    });
}

constexpr float kShadow = .14f;
constexpr double kShadowRadius = 3, kShadowDrop = 1;

double signSize(double height) { return height >= kComposer ? 14 : 13; }
} // namespace

namespace ink {
Color primary() { return tone({1, 1}, {0, kInk}); }
Color sub() { return tone({1, .86f}, {0, kInk}); }
Color fill() { return tone({1, .11f}, {1, .70f}); }
Color part() {
    return Color::dynamic([](const TraitCollection &traits) {
        return accent::glassPart(traits.userInterfaceStyle != UserInterfaceStyle::Dark);
    });
}
Color solid() {
    return Color::dynamic([](const TraitCollection &traits) {
        return traits.userInterfaceStyle == UserInterfaceStyle::Dark ? Color::withWhite(1, .70f) : accent::lightSolid(.86f);
    });
}
Color paper() { return tone({.07f, 1}, {.96f, 1}); }
} // namespace ink

Font font(double size, FontWeight weight) { return Font::systemFont(size, weight); }

Font mono(double size, bool bold) {
    static const auto regular = Font::named("Adwaita-Mono", 14).value_or(Font::systemFont(14));
    static const auto heavy = Font::named("Adwaita-Mono-Bold", 14).value_or(Font::systemFont(14, FontWeight::Bold));
    return (bold ? heavy : regular).withSize(size);
}

LabelPtr makeLabel(Font face, Color color, std::string text) {
    auto label = std::make_shared<InkLabel>();
    label->setFont(std::move(face));
    label->setTextColor(std::move(color));
    label->setText(std::move(text));
    label->setUserInteractionEnabled(false);
    return label;
}

double heightOf(const LabelPtr &label, double width) { return std::ceil(label->sizeThatFits({width, 0}).height); }

std::shared_ptr<const Image> symbol(std::string_view name, double size, ImageSymbolWeight weight) {
    return Image::systemNamed(name, ImageSymbolConfiguration::withPointSize(size, weight)
                                        .applying(ImageSymbolConfiguration::withDisplayScale(kScale)));
}

IconPtr makeIcon(std::string_view name, double size) {
    auto icon = std::make_shared<InkImageView>(name.empty() ? nullptr : symbol(name, size));
    icon->setTintColor(ink::primary());
    icon->setUserInteractionEnabled(false);
    return icon;
}

void placeIcon(const IconPtr &icon, ipr::Rect box) {
    const auto size = icon->sizeThatFits({});
    const auto snap = [](double value) { return std::round(value * kScale) / kScale; };
    icon->setFrame({snap(box.origin.x + (box.size.width - size.width) / 2),
                    snap(box.origin.y + (box.size.height - size.height) / 2), size.width, size.height});
}

void lift(View &view) {
    const auto layer = view.layer();
    layer->setShadowColor({0, 0, 0, 1});
    layer->setShadowOpacity(kShadow);
    layer->setShadowRadius(kShadowRadius);
    layer->setShadowOffset({0, kShadowDrop});
}

ButtonPtr makeButton(Style style, std::string title, std::string_view icon, double height, Action action) {
    ButtonConfiguration look;
    look.style = style;
    look.cornerRadius = height / 2;
    look.contentInsets = title.empty() || style == Style::Plain ? ButtonInsets{0, 0, 0, 0} : ButtonInsets{0, 12, 0, 12};
    look.titleFont = font(12.5, FontWeight::Semibold);
    if (!icon.empty()) look.image = symbol(icon, signSize(height), ImageSymbolWeight::Semibold);
    if (!title.empty()) look.title = std::move(title);
    look.foregroundColor = style == Style::Filled ? ink::paper() : ink::primary();
    if (style == Style::Gray) look.backgroundColor = ink::fill();
    if (style == Style::Filled) look.backgroundColor = ink::solid();
    auto button = std::make_shared<InkedControl<Button>>();
    button->setConfiguration(look);
    if (style == Style::Gray) {
        button->layer()->setCornerRadius(height / 2);
        button->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
        lift(*button);
    }
    button->setAction([perform = std::move(action)](const auto &) { perform(); });
    return button;
}

void setTitle(const ButtonPtr &button, const std::string &title) {
    auto look = *button->configuration();
    if (look.title == title) return;
    look.title = title;
    button->setConfiguration(look);
}

void setIcon(const ButtonPtr &button, std::string_view icon, double height) {
    auto look = *button->configuration();
    look.image = symbol(icon, signSize(height), ImageSymbolWeight::Semibold);
    button->setConfiguration(look);
}

std::shared_ptr<LinuxTextField> makeField() {
    auto field = std::make_shared<LinuxTextField>();
    InkWatch::on(*field);
    field->setFont(font(13));
    field->setTextColor(ink::primary());
    field->setPlaceholderColor(ink::primary()); // on the fill, as on a chosen row
    field->setTintColor(ink::primary());
    field->setContentInsets({0, 14, 0, 14});
    field->setBackgroundColor(ink::fill());
    field->layer()->setCornerRadius(kComposer / 2);
    field->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    lift(*field);
    return field;
}

SpinnerPtr makeSpinner() {
    auto spinner = std::make_shared<ActivityIndicatorView>(ActivityIndicatorViewStyle::Medium);
    spinner->setColor(ink::primary());
    spinner->setHidesWhenStopped(true);
    return spinner;
}

void setBusy(const SpinnerPtr &spinner, bool running) {
    if (running && !spinner->isAnimating()) spinner->startAnimating();
    if (!running && spinner->isAnimating()) spinner->stopAnimating();
}

std::shared_ptr<Switch> makeSwitch(std::function<void(bool)> changed) {
    auto view = std::make_shared<CompactSwitch>();
    view->setOnTintColor(ink::part());
    layRail(*view, CompactSwitch::kHeight);
    view->addAction([weak = std::weak_ptr<Switch>(view), changed = std::move(changed)](const auto &) {
        if (const auto self = weak.lock()) changed(self->isOn());
    }, ControlEvent::ValueChanged);
    return view;
}

// ---- Segments ----

std::shared_ptr<Segments> Segments::create(std::function<void(size_t)> chosen) {
    auto view = std::make_shared<Segments>();
    view->addAction([weak = std::weak_ptr<Segments>(view), chosen = std::move(chosen)](const auto &) {
        const auto self = weak.lock();
        if (self && self->selectedSegmentIndex()) chosen(*self->selectedSegmentIndex());
    }, ControlEvent::ValueChanged);
    return view;
}

void Segments::setTitles(const std::vector<std::string> &titles) {
    std::vector<Segment> segments;
    for (const auto &title : titles) segments.push_back({.title = title, .image = nullptr});
    setSegments(std::move(segments));
    liquidLensView()->setRestingBackgroundColor(ink::fill());
    liquidLensView()->setRestingShadow(LiquidLensRestingShadow{
        .color = Color::black(), .opacity = kShadow, .radius = kShadowRadius, .offset = {0, kShadowDrop}});
    soften();
}

// The control writes its titles in the system's label color, black or white in full, each time one is chosen.
// The view each of them is in, some levels down, takes that to the ink of the panel.
void Segments::soften() {
    const bool white = isWhiteInk(ink::primary(), traitCollection());
    const double alpha = white ? 1 : kInk;
    const auto visit = [white, alpha](const auto &self, const View &view) -> void {
        for (const auto &child : view.allSubviews()) {
            if (child->layer()->name() == "SegmentView") {
                child->setAlpha(alpha);
                setInkShadow(*child, white);
            } else self(self, *child);
        }
    };
    visit(visit, *this);
}

void Segments::layoutSubviews() {
    SegmentedControl::layoutSubviews();
    soften();
}

void Segments::traitCollectionDidChange(const TraitCollection &previous) {
    SegmentedControl::traitCollectionDidChange(previous);
    soften();
}

std::shared_ptr<ScrollView> makeScroll() {
    auto scroll = std::make_shared<ScrollView>();
    scroll->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
    scroll->topEdgeEffect().setHidden(true);
    scroll->setShowsHorizontalScrollIndicator(false);
    scroll->setClipsToBounds(true);
    scroll->setDelaysContentTouches(false);
    return scroll;
}

// ---- Fade ----

std::shared_ptr<Fade> Fade::around(std::shared_ptr<ScrollView> scroll) {
    auto fade = std::make_shared<Fade>();
    fade->addSubview(scroll);
    fade->scroll_ = std::move(scroll);
    fade->mask_ = std::make_shared<ipr::GradientLayer>();
    return fade;
}

void Fade::update() {
    constexpr double depth = 20;
    const auto size = bounds().size;
    const double y = scroll_->contentOffset().y;
    const bool above = y > scroll_->minimumContentOffset().y + 1, below = y < scroll_->maximumContentOffset().y - 1;
    if (size == size_ && above == above_ && below == below_) return;
    size_ = size;
    above_ = above;
    below_ = below;
    if (size.height < 2 * depth || (!above && !below)) {
        layer()->setMask(nullptr);
        return;
    }
    const ipr::Color solid{0, 0, 0, 1}, clear{0, 0, 0, 0};
    const double edge = depth / size.height;
    mask_->setFrame({0, 0, size.width, size.height});
    mask_->setColors({above ? clear : solid, solid, solid, below ? clear : solid});
    mask_->setLocations(std::vector<double>{0, edge, 1 - edge, 1});
    layer()->setMask(mask_);
}

} // namespace os_shell::agent
