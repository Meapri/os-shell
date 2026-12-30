#include "Controls.h"
#include "UiUi/Gestures/TapGestureRecognizer/TapGestureRecognizer.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/VisualEffects/GlassEffect.h"
#include <algorithm>
#include <cmath>
#include <iostream>

namespace settings {
namespace {
using namespace uiui;

ipr::Point midpoint(ipr::Rect rect) {
    return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
}

ipr::Point thumbPoint(const Slider &slider, float value) {
    const auto bounds = slider.bounds();
    return midpoint(slider.thumbRectForBounds(bounds, slider.trackRectForBounds(bounds), value));
}

// The SDK follows the thumb. A desktop click beside it should also jump to that spot, through the SDK's own thumb
// geometry, value animation and action delivery.
class TrackTap final : public TapGestureRecognizer {
    public:
    void jump() {
        auto slider = std::dynamic_pointer_cast<Slider>(view());
        if (!slider || !slider->isEnabled() || slider->isInteractivelyTracking()) return;
        const auto tap = locationInView(slider);
        const double start = thumbPoint(*slider, 0).x, end = thumbPoint(*slider, 1).x;
        if (!tap || end == start) return;
        double fraction = std::clamp((tap->x - start) / (end - start), 0.0, 1.0);
        if (std::abs(tap->x - start) < 2) fraction = 0;
        if (std::abs(tap->x - end) < 2) fraction = 1;
        slider->setValue(float(fraction), true);
        slider->sendActionsForControlEvents(ControlEvent::ValueChanged);
    }
};

Color mixed(Color under, Color over, float amount) {
    const auto a = under.components(), b = over.components();
    return {float(a.red + (b.red - a.red) * amount), float(a.green + (b.green - a.green) * amount),
            float(a.blue + (b.blue - a.blue) * amount), 1};
}
} // namespace

void Targets::add(std::string name, const Node &view, std::optional<ipr::Point> point) {
    if (!name.empty()) items.push_back({std::move(name), view, point});
}

void Targets::print(const Node &window) const {
    for (const auto &target : items) {
        auto view = target.view.lock();
        if (!view || view->isHidden()) continue;
        auto p = view->convertPointToView(target.point.value_or(midpoint(view->bounds())), window);
        if (!p) continue;
        std::string name = target.name;
        std::replace_if(name.begin(), name.end(), [](char c) { return c == '\n' || c == '\r' || c == '|'; }, ' ');
        std::cout << "control|" << name << "|" << std::lround(p->x) << "|" << std::lround(p->y) << "\n";
    }
}

// ---- PressButton ----

void PressButton::setFills(Color rest, Color hover, Color press) {
    rest_ = rest;
    hover_ = hover;
    press_ = press;
    fill(0);
}

void PressButton::setContent(const std::string &title, const Type &type, Color ink, Picture image, double padding,
                             double gap, bool leading) {
    ButtonConfiguration config;
    config.style = ButtonConfiguration::Style::Plain;
    if (!title.empty()) config.title = title;
    config.fontSize = type.size;
    config.titleFont = font(type);
    config.contentInsets = {0, padding, 0, leading ? 0 : padding};
    config.imagePadding = config.title && image ? gap : 0;
    config.image = std::move(image);
    config.cornerRadius = std::min(bounds().size.height / 2, 22.);
    config.foregroundColor = ink;
    setTintColor(ink);
    setShouldAdaptToMaterials(false);
    setAutomaticallyUpdatesConfiguration(false);
    setContentHorizontalAlignment(leading ? ButtonHorizontalAlignment::Leading : ButtonHorizontalAlignment::Center);
    setPointerInteractionEnabled(true);
    setConfiguration(std::move(config));
}

std::optional<PointerStyle> PressButton::pointerInteractionStyleForRegion(PointerInteraction &,
                                                                          const std::shared_ptr<PointerRegion> &) {
    return PointerStyle::systemPointerStyle();
}

void PressButton::pointerInteractionWillEnterRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &,
                                                    PointerInteractionAnimator &) {
    hovered_ = true;
    fill(.08);
}

void PressButton::pointerInteractionWillExitRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &,
                                                   PointerInteractionAnimator &) {
    hovered_ = false;
    fill(.11);
}

void PressButton::stateDidChange() {
    Button::stateDidChange();
    fill(isHighlighted() ? 0 : .11);
}

void PressButton::fill(double seconds) {
    const Color next = !isEnabled() ? rest_ : isHighlighted() ? press_ : hovered_ ? hover_ : rest_;
    if (seconds <= 0) {
        View::performWithoutAnimation([&] { setBackgroundColor(next); });
        return;
    }
    View::animate(seconds, 0, {AnimationCurve::EaseOut}, [this, next] { setBackgroundColor(next); });
}

void makeGlass(const std::shared_ptr<VisualEffectView> &view, GlassEffectStyle style, double radius, bool dark) {
    if (!view->effect()) view->setEffect(GlassEffect::effectWithStyle(style));
    view->setContinuousCornerRadius(radius);
    // The local recipe fills Regular with more white than the compositor's; only there, and only in the light.
    if (style == GlassEffectStyle::Regular)
        view->setGlassTintAmountOverride(dark ? std::nullopt : std::optional(.15));
}

double textWidth(const std::string &value, const Type &type) {
    static const auto ruler = std::make_shared<Label>();
    ruler->setFont(font(type));
    ruler->setText(value);
    return std::ceil(ruler->intrinsicContentSize().width);
}

// ---- Form ----

Form::~Form() { stopIndicators(); }

void Form::begin(const Theme &theme) {
    colors = theme;
    cursor_ = 0;
    targets.clear();
}

void Form::stopIndicators() {
    for (auto &node : nodes_)
        if (auto indicator = std::dynamic_pointer_cast<ActivityIndicatorView>(node)) indicator->stopAnimating();
}

void Form::trim() {
    while (nodes_.size() > cursor_) {
        auto &node = nodes_.back();
        if (auto indicator = std::dynamic_pointer_cast<ActivityIndicatorView>(node)) indicator->stopAnimating();
        node->removeFromSuperview();
        nodes_.pop_back();
    }
}

void Form::finish() {
    trim();
    drawFocus();
}

std::vector<std::shared_ptr<Control>> Form::stops() const {
    std::vector<std::shared_ptr<Control>> found;
    for (const auto &node : nodes_)
        if (auto control = std::dynamic_pointer_cast<Control>(node); control && control->isEnabled())
            found.push_back(control);
    return found;
}

std::optional<ipr::Rect> Form::moveFocus(int step) {
    const auto all = stops();
    if (!step || all.empty()) {
        focus_.reset();
    } else {
        const auto at = std::ranges::find(all, focus_.lock());
        const int count = int(all.size());
        const int next = at == all.end() ? (step > 0 ? 0 : count - 1) : (int(at - all.begin()) + step + count) % count;
        focus_ = all[size_t(next)];
    }
    drawFocus();
    return ring_ ? std::optional(frameOf(*ring_)) : std::nullopt;
}

// Two points clear of the control, two points wide, concentric with it.
void Form::drawFocus() {
    const auto control = focus_.lock();
    if (!control || !control->superview() || !control->isEnabled()) {
        if (ring_) ring_->removeFromSuperview();
        ring_.reset();
        focus_.reset();
        return;
    }
    // A button in glass is as large as its glass, which would cut the ring off
    auto shape = std::static_pointer_cast<View>(control);
    for (auto up = shape->superview(); up; up = up->superview())
        if (std::dynamic_pointer_cast<VisualEffectView>(up) && up->bounds().size == shape->bounds().size) shape = up;
    const auto parent = shape->superview();
    if (!parent) return;
    if (!ring_ || ring_->superview() != parent) {
        if (ring_) ring_->removeFromSuperview();
        ring_ = std::make_shared<ImageView>();
        ring_->setUserInteractionEnabled(false);
        parent->addSubview(ring_);
    }
    const auto frame = frameOf(*shape);
    const auto button = std::dynamic_pointer_cast<PressButton>(control);
    const double radius = button ? button->layer()->cornerRadius() : frame.size.height / 2;
    const ipr::Size size{frame.size.width + 8, frame.size.height + 8};
    if (ring_->bounds().size != size)
        ring_->setImage(outline(size, radius + 4, std::max(1., parent->traitCollection().displayScale)));
    ring_->setFrame({frame.origin.x - 4, frame.origin.y - 4, size.width, size.height});
    ring_->setTintColor(colors.point);
}

bool Form::useFocus(Key key) {
    const auto control = focus_.lock();
    if (!control || !control->isEnabled()) return false;
    const int way = key == Key::Less ? -1 : 1;
    if (auto button = std::dynamic_pointer_cast<Button>(control)) {
        if (key == Key::Press) button->sendActionsForControlEvents(ControlEvent::TouchUpInside);
    } else if (auto toggle = std::dynamic_pointer_cast<Switch>(control)) {
        const bool next = key == Key::Press ? !toggle->isOn() : way > 0;
        if (next == toggle->isOn()) return true;
        toggle->setOn(next, true);
        toggle->sendActionsForControlEvents(ControlEvent::ValueChanged);
    } else if (key == Key::Press) {
        return true;
    } else if (auto slider = std::dynamic_pointer_cast<Slider>(control)) {
        slider->setValue(std::clamp(slider->value() + float(way) * .05f, 0.f, 1.f), true);
        slider->sendActionsForControlEvents(ControlEvent::ValueChanged);
    } else if (auto stepper = std::dynamic_pointer_cast<Stepper>(control)) {
        stepper->setValue(stepper->value() + way);
        stepper->sendActionsForControlEvents(ControlEvent::ValueChanged);
    } else if (auto segments = std::dynamic_pointer_cast<SegmentedControl>(control)) {
        const int count = int(segments->numberOfSegments());
        const int next = std::clamp(int(segments->selectedSegmentIndex().value_or(0)) + way, 0, std::max(0, count - 1));
        if (segments->selectedSegmentIndex() == size_t(next)) return true;
        segments->setSelectedSegmentIndex(size_t(next), true);
        segments->sendActionsForControlEvents(ControlEvent::ValueChanged);
    }
    return true;
}

std::shared_ptr<Label> Form::text(const Node &parent, ipr::Point at, double width, const std::string &value,
                                  const Type &type, Color color, TextAlignment alignment) {
    auto label = place<Label>(parent, {at.x, at.y, width, type.line});
    label->setUserInteractionEnabled(false);
    label->setShouldAdaptToMaterials(false);
    label->setNumberOfLines(1);
    label->setFont(font(type));
    label->setTextColor(color);
    label->setTextAlignment(alignment);
    label->setLineBreakMode(LineBreakMode::TruncatingTail);
    label->setText(value);
    return label;
}

double Form::paragraph(const Node &parent, ipr::Point at, double width, const std::string &value, const Type &type,
                       Color color) {
    auto label = place<Label>(parent, {at.x, at.y, width, type.line});
    label->setUserInteractionEnabled(false);
    label->setShouldAdaptToMaterials(false);
    label->setNumberOfLines(0);
    TextAttributes attributes;
    attributes.font = font(type);
    attributes.foregroundColor = color;
    ParagraphStyle style;
    style.minimumLineHeight = style.maximumLineHeight = type.line;
    attributes.paragraphStyle = style;
    label->setAttributedText(AttributedString(value, attributes));
    const double lines = std::max(1., std::round(label->sizeThatFits({width, 0}).height / type.line));
    label->setFrame({at.x, at.y, width, lines * type.line});
    return lines * type.line;
}

std::shared_ptr<ImageView> Form::icon(const Node &parent, ipr::Point at, const Picture &picture, Color tint,
                                      double box) {
    auto view = place<ImageView>(parent, {at.x, at.y, box, box});
    view->setUserInteractionEnabled(false);
    view->setContentGravity(ipr::ContentGravity::Center);
    view->setImage(picture);
    view->setTintColor(tint);
    return view;
}

void Form::line(const Node &parent, double x, double y, double width) {
    const auto scale = std::max(1., parent->traitCollection().displayScale);
    auto view = place(parent, {x, std::round(y * scale) / scale, width, 1 / scale});
    view->setBackgroundColor(colors.rule);
    view->setUserInteractionEnabled(false);
}

std::shared_ptr<PressButton> Form::link(const Node &parent, double right, double centerY, std::string name,
                                        const std::string &title, Action action, std::optional<Color> ink,
                                        Picture image) {
    constexpr double inset = 12;
    const double w = textWidth(title, type::label) + 2 * inset + (image ? 16 + 6 : 0);
    auto button = place<PressButton>(parent, {right - w + inset, centerY - 22, w, 44});
    const bool enabled = bool(action);
    round(button, 12);
    button->setContent(title, type::label, enabled ? ink.value_or(colors.point) : colors.sub, std::move(image), 0, 6);
    button->setFills(colors.none(), colors.hover(), colors.press());
    button->setEnabled(enabled);
    button->setAction([action = std::move(action)](const auto &) { if (action) action(); });
    targets.add(std::move(name), button);
    return button;
}

std::shared_ptr<PressButton> Form::filled(const Node &parent, ipr::Rect frame, std::string name,
                                          const std::string &title, Action action, Picture image) {
    auto button = place<PressButton>(parent, frame);
    const bool enabled = bool(action);
    round(button, frame.size.height / 2);
    button->setContent(title, type::chosen, enabled ? colors.onSolid : colors.sub, std::move(image));
    // Towards the ink, never away from it: the words keep at least the contrast they have at rest.
    const Color deep = colors.dark ? rgb(0xFFFFFF) : colors.ink;
    if (enabled) button->setFills(colors.solid, mixed(colors.solid, deep, .06f), mixed(colors.solid, deep, .12f));
    else button->setFills(colors.hover(), colors.hover(), colors.hover());
    button->setEnabled(enabled);
    button->setAction([action = std::move(action)](const auto &) { if (action) action(); });
    targets.add(std::move(name), button);
    return button;
}

std::shared_ptr<PressButton> Form::glassy(const Node &parent, ipr::Rect frame, std::string name,
                                          const std::string &title, Action action, Picture image,
                                          std::optional<Color> ink) {
    auto glass = place<VisualEffectView>(parent, frame);
    makeGlass(glass, GlassEffectStyle::Clear, frame.size.height / 2, colors.dark);
    auto button = place<PressButton>(glass->contentView(), {0, 0, frame.size.width, frame.size.height});
    const bool enabled = bool(action);
    round(button, frame.size.height / 2);
    button->setContent(title, type::control, enabled ? ink.value_or(colors.ink) : colors.sub, std::move(image));
    button->setFills(colors.none(), colors.hover(), colors.press());
    button->setEnabled(enabled);
    button->setAction([action = std::move(action)](const auto &) { if (action) action(); });
    targets.add(std::move(name), button);
    return button;
}

void Form::toggle(const Node &parent, double right, double centerY, const std::string &name, bool on,
                  std::function<void(bool)> change, bool enabled) {
    auto control = place<Switch>(parent, {right - 63, centerY - 14, 63, 28});
    control->setOnTintColor(colors.switchOn);
    control->setEnabled(enabled);
    if (control->isOn() != on) control->setOn(on, bool(control->window()));
    control->setAction([change = std::move(change)](const auto &source) {
        change(std::static_pointer_cast<Switch>(source)->isOn());
    });
    targets.add(name, control);
}

void Form::segments(const Node &parent, ipr::Rect frame, const std::string &name, const std::vector<Choice> &choices,
                    const std::string &value, std::function<void(const std::string &)> change, bool enabled) {
    auto control = place<SegmentedControl>(parent, frame);
    const auto existing = control->segments();
    std::vector<Segment> items;
    std::optional<size_t> selected;
    bool fresh = existing.size() != choices.size();
    for (size_t i = 0; i < choices.size(); ++i) {
        const auto &choice = choices[i];
        const auto image = choice.image ? symbol(choice.image, 17) : Picture{};
        if (!fresh && (existing[i].title != choice.label || existing[i].image != image)) fresh = true;
        if (value == choice.value) selected = i;
        items.push_back({choice.label, image, true, 0});
    }
    if (fresh) {
        control->setSegments(std::move(items));
        control->setPointerInteractionEnabled(true);
    }
    if (!control->isTracking() && control->selectedSegmentIndex() != selected)
        control->setSelectedSegmentIndex(selected, !fresh);
    control->setEnabled(enabled);
    control->setAction([choices, change = std::move(change)](const auto &source) {
        const auto i = std::static_pointer_cast<SegmentedControl>(source)->selectedSegmentIndex();
        if (i && *i < choices.size()) change(choices[*i].value);
    });
    control->layoutIfNeeded();
    const auto frames = control->segmentFrames();
    for (size_t i = 0; i < choices.size() && i < frames.size(); ++i)
        targets.add(name + "/" + choices[i].label, control, midpoint(frames[i]));
}

void Form::slider(const Node &parent, ipr::Rect frame, const std::string &name, double fraction,
                  std::function<void(double)> change, bool enabled, bool continuous) {
    auto slider = place<Slider>(parent, frame);
    if (!slider->minimumTrackTintColor()) {
        auto tap = std::make_shared<TrackTap>();
        tap->addTarget(tap, &TrackTap::jump);
        slider->addGestureRecognizer(tap);
    }
    slider->setEnabled(enabled);
    slider->setMinimumTrackTintColor(colors.track);
    slider->setMaximumTrackTintColor(colors.rest);
    slider->setThumbTintColor(colors.thumb);
    slider->setContinuous(continuous);
    if (!slider->isTracking() && std::abs(slider->value() - fraction) > .0001)
        slider->setValue(float(std::clamp(fraction, 0., 1.)));
    slider->setAction([change = std::move(change)](const auto &source) {
        change(std::static_pointer_cast<Slider>(source)->value());
    });
    targets.add(name + "/0%", slider, thumbPoint(*slider, 0));
    targets.add(name + "/100%", slider, thumbPoint(*slider, 1));
}

void Form::stepper(const Node &parent, double right, double centerY, const std::string &name, double value,
                   std::function<void(double)> change, bool enabled) {
    auto control = place<Stepper>(parent, {right - 94, centerY - 16, 94, 32});
    control->setEnabled(enabled);
    if (!control->isTracking() && std::abs(control->value() - value) > .001) control->setValue(value);
    control->setAction([change = std::move(change)](const auto &source) {
        change(std::static_pointer_cast<Stepper>(source)->value());
    });
    targets.add(name + "/−", control, ipr::Point{23, 16});
    targets.add(name + "/+", control, ipr::Point{71, 16});
}

void Form::progress(const Node &parent, ipr::Rect frame, double fraction, Color tint) {
    auto bar = place<ProgressView>(parent, frame);
    bar->setProgressTintColor(tint);
    bar->setTrackTintColor(colors.rest);
    if (std::abs(bar->progress() - fraction) > .0001) bar->setProgress(float(fraction), bar->progress() > 0);
}

void Form::busy(const Node &parent, ipr::Point center, bool active, bool large) {
    const double side = large ? 37 : 20;
    auto indicator = place<ActivityIndicatorView>(parent, {center.x - side / 2, center.y - side / 2, side, side});
    if (large) indicator->setActivityIndicatorViewStyle(ActivityIndicatorViewStyle::Large);
    indicator->setColor(colors.sub);
    if (active && !indicator->isAnimating()) indicator->startAnimating();
    if (!active) indicator->stopAnimating();
}
} // namespace settings
