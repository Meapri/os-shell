#include "Controls.h"
#include "os_shell/compact.hpp"
#include "UiUi/Gestures/TapGestureRecognizer/TapGestureRecognizer.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Views/LiquidLens/LiquidLensView.h"
#include <algorithm>
#include <cmath>
#include <iostream>

namespace settings {
using namespace os_shell;
namespace {
using namespace uiui;

const LiquidLensRestingShadow kKnobShadow{Color::black(), .26, 3, {0, 1}}, kPillShadow{Color::black(), .14, 3, {0, 1}};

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

// A white knob is lost on a white card without a shadow of its own. The SDK sets its fainter one again whenever a
// color changes, so this follows every layout.
class ShadedSlider final : public CompactSlider {
    protected:
    void layoutSubviews() override {
        Slider::layoutSubviews();
        if (const auto lens = liquidLensView()) lens->setRestingShadow(kKnobShadow);
    }
    void traitCollectionDidChange(const TraitCollection &previous) override {
        Slider::traitCollectionDidChange(previous);
        setNeedsLayout();
    }
    void tintColorDidChange() override {
        Slider::tintColorDidChange();
        setNeedsLayout();
    }
};

// The SDK's own greys lean towards blue. The part named `layer` of a control gets one that does not.
void paintPart(const Node &view, std::string_view layer, Color color) {
    for (const auto &part : view->subviews()) {
        if (part->layer()->name() == layer) part->setBackgroundColor(color);
        else paintPart(part, layer, color);
    }
}

// The track of a switch that is off has no name, only the SDK's bluish grey. It gets the same grey without the blue.
void paintOff(const Node &view) {
    static const Color grey = Color::dynamic([](const TraitCollection &traits) {
        return Color::withWhite(traits.userInterfaceStyle == UserInterfaceStyle::Dark ? .93f : .24f, .3f);
    });
    for (const auto &part : view->subviews()) {
        if (part->backgroundColor() == Color::tertiaryLabel()) part->setBackgroundColor(grey);
        else paintOff(part);
    }
}
} // namespace

void paintLabels(const Node &view, Color color) {
    for (const auto &part : view->subviews()) {
        if (const auto label = std::dynamic_pointer_cast<Label>(part)) label->setTextColor(color);
        else paintLabels(part, color);
    }
}

void Targets::add(std::string name, const Node &view, std::optional<ipr::Point> point) {
    if (!name.empty()) items.push_back({std::move(name), view, point});
}

void Targets::print(const Node &window, const Find &find) const {
    for (const auto &target : items) {
        auto view = target.view.lock();
        if (!view || view->isHidden()) continue;
        const auto point = target.point.value_or(midpoint(view->bounds()));
        auto p = view->window() ? view->convertPointToView(point, window) : std::nullopt;
        if (!p && find) p = find(view, point);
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
    for (auto &[parent, slot] : slots_) slot.used = 0;
    order_.clear();
    targets.clear();
}

void Form::stopIndicators() {
    for (auto &[parent, slot] : slots_)
        for (auto &node : slot.nodes)
            if (auto indicator = std::dynamic_pointer_cast<ActivityIndicatorView>(node)) indicator->stopAnimating();
}

void Form::trim(Slot &slot) {
    while (slot.nodes.size() > slot.used) {
        const auto node = slot.nodes.back();
        slot.nodes.pop_back();
        if (auto indicator = std::dynamic_pointer_cast<ActivityIndicatorView>(node)) indicator->stopAnimating();
        node->removeFromSuperview();
    }
}

void Form::finish(bool keepRest) {
    if (!keepRest) {
        for (auto &[parent, slot] : slots_) trim(slot);
        std::erase_if(slots_, [](const auto &entry) { return entry.second.nodes.empty(); });
    }
    drawFocus();
}

bool Form::isHeld() const {
    for (const auto &[parent, slot] : slots_) {
        for (const auto &node : slot.nodes) {
            const auto control = std::dynamic_pointer_cast<Control>(node);
            if (!control) continue;
            if (control->isTracking()) return true;
            // A press beside the thumb of a slider belongs to its recognizer alone
            for (const auto &recognizer : control->gestureRecognizers())
                if (std::dynamic_pointer_cast<TrackTap>(recognizer) && recognizer->numberOfTouches()) return true;
        }
    }
    return false;
}

std::vector<std::shared_ptr<Control>> Form::stops() const {
    std::vector<std::shared_ptr<Control>> found;
    for (const auto &node : order_)
        if (auto control = std::dynamic_pointer_cast<Control>(node); control && control->isEnabled())
            found.push_back(control);
    return found;
}

void Form::moveFocus(int step, const std::function<void(const Node &)> &reveal) {
    const auto all = stops();
    if (!step || all.empty()) {
        focus_.reset();
    } else {
        const auto at = std::ranges::find(all, focus_.lock());
        const int count = int(all.size());
        const int next = at == all.end() ? (step > 0 ? 0 : count - 1) : (int(at - all.begin()) + step + count) % count;
        focus_ = all[size_t(next)];
        if (reveal) reveal(all[size_t(next)]->superview());
    }
    drawFocus();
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
    const auto parent = control->superview();
    if (!ring_ || ring_->superview() != parent) {
        if (ring_) ring_->removeFromSuperview();
        ring_ = std::make_shared<ImageView>();
        ring_->setUserInteractionEnabled(false);
        parent->addSubview(ring_);
    }
    const auto frame = frameOf(*control);
    const auto button = std::dynamic_pointer_cast<PressButton>(control);
    const double radius = button ? button->layer()->cornerRadius() : frame.size.height / 2;
    const ipr::Size size{frame.size.width + 8, frame.size.height + 8};
    if (ring_->bounds().size != size)
        ring_->setImage(outline(size, radius + 4, std::max(1., parent->traitCollection().displayScale)));
    ring_->setFrame({frame.origin.x - 4, frame.origin.y - 4, size.width, size.height});
    ring_->setTintColor(colors.ink);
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

// Sets `value` in lines of this width. Returns how tall they are.
static double wrap(Label &label, double width, const std::string &value, const Type &type, Color color) {
    label.setNumberOfLines(0);
    TextAttributes attributes;
    attributes.font = font(type);
    attributes.foregroundColor = color;
    ParagraphStyle style;
    style.minimumLineHeight = style.maximumLineHeight = type.line;
    attributes.paragraphStyle = style;
    label.setAttributedText(AttributedString(value, attributes));
    return std::max(1., std::round(label.sizeThatFits({width, 0}).height / type.line)) * type.line;
}

double Form::heightOf(double width, const std::string &value, const Type &type) {
    return wrap(*std::make_shared<Label>(), width, value, type, {});
}

double Form::paragraph(const Node &parent, ipr::Point at, double width, const std::string &value, const Type &type,
                       Color color) {
    auto label = place<Label>(parent, {at.x, at.y, width, type.line});
    label->setUserInteractionEnabled(false);
    label->setShouldAdaptToMaterials(false);
    const double height = wrap(*label, width, value, type, color);
    label->setFrame({at.x, at.y, width, height});
    return height;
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

std::shared_ptr<PressButton> Form::press(const Node &parent, ipr::Rect frame, std::string name,
                                         const std::string &title, const Type &type, Action action, Picture image,
                                         Color ink, Color rest, Color hover, Color held) {
    auto button = place<PressButton>(parent, frame);
    const bool enabled = bool(action);
    round(button, frame.size.height / 2);
    button->setContent(title, type, enabled ? ink : colors.faint, std::move(image));
    // What cannot be pressed has no ground of its own
    if (enabled) button->setFills(rest, hover, held);
    else button->setFills(colors.none(), colors.none(), colors.none());
    button->setEnabled(enabled);
    button->setAction([action = std::move(action)](const auto &) { if (action) action(); });
    targets.add(std::move(name), button);
    return button;
}

std::shared_ptr<PressButton> Form::button(const Node &parent, double right, double centerY, std::string name,
                                          const std::string &title, Action action, bool plain) {
    const double w = textWidth(title, type::strong) + 24;
    return press(parent, {right - w, centerY - 14, w, 28}, std::move(name), title, type::strong, std::move(action), {},
                 colors.ink, plain ? colors.none() : colors.fill, plain ? colors.fill : colors.hover, colors.press);
}

std::shared_ptr<PressButton> Form::grey(const Node &parent, ipr::Rect frame, std::string name, const std::string &title,
                                        Action action, Picture image) {
    return press(parent, frame, std::move(name), title, type::strong, std::move(action), std::move(image), colors.ink,
                 colors.fill, colors.hover, colors.press);
}

std::shared_ptr<PressButton> Form::filled(const Node &parent, ipr::Rect frame, std::string name,
                                          const std::string &title, Action action) {
    // Towards the ink, never away from it: the words keep at least the contrast they have at rest.
    const float at = colors.dark ? .92f : .70f;
    return press(parent, frame, std::move(name), title, type::strong, std::move(action), {}, colors.onSolid,
                 colors.solid, colors.solid.withAlphaComponent(at + .04f), colors.solid.withAlphaComponent(at + .08f));
}

void Form::toggle(const Node &parent, double right, double centerY, const std::string &name, bool on,
                  std::function<void(bool)> change, bool enabled) {
    auto control = place<CompactSwitch>(parent, CompactSwitch::frame(right, centerY));
    control->setOnTintColor(colors.on);
    control->layoutIfNeeded();
    paintOff(control);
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
        if (!fresh && existing[i].title != choice.label) fresh = true;
        if (value == choice.value) selected = i;
        items.push_back({choice.label, {}, true, 0});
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
    paintPart(control, "SegmentedControlBackground", colors.well);
    paintLabels(control, enabled ? colors.ink : colors.faint);
    control->liquidLensView()->setRestingBackgroundColor(colors.pill);
    control->liquidLensView()->setRestingShadow(kPillShadow);
    const auto frames = control->segmentFrames();
    for (size_t i = 0; i < choices.size() && i < frames.size(); ++i)
        targets.add(name + "/" + choices[i].label, control, midpoint(frames[i]));
}

void Form::slider(const Node &parent, ipr::Rect frame, const std::string &name, double fraction,
                  std::function<void(double)> change, bool enabled, bool continuous, const char *low,
                  const char *high) {
    auto slider = place<ShadedSlider>(parent, frame);
    if (!slider->minimumTrackTintColor()) {
        auto tap = std::make_shared<TrackTap>();
        tap->addTarget(tap, &TrackTap::jump);
        slider->addGestureRecognizer(tap);
    }
    slider->setEnabled(enabled);
    slider->setMinimumTrackTintColor(colors.part);
    slider->setMaximumTrackTintColor(colors.rest);
    slider->setTintColor(colors.ink); // of the two symbols
    if (low && !slider->minimumValueImage()) {
        slider->setMinimumValueImage(symbol(low, 14 / kCompact));
        slider->setMaximumValueImage(symbol(high, 14 / kCompact));
    }
    slider->setContinuous(continuous);
    if (!slider->isTracking() && std::abs(slider->value() - fraction) > .0001)
        slider->setValue(float(std::clamp(fraction, 0., 1.)));
    slider->setAction([change = std::move(change)](const auto &source) {
        change(std::static_pointer_cast<Slider>(source)->value());
    });
    targets.add(name + "/0%", slider, thumbPoint(*slider, 0));
    targets.add(name + "/100%", slider, thumbPoint(*slider, 1));
}

void Form::progress(const Node &parent, ipr::Rect frame, double fraction) {
    auto bar = place<ProgressView>(parent, frame);
    bar->setProgressTintColor(colors.part);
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
