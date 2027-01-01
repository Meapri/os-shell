#include "Controls.h"
#include "os_shell/compact.hpp"
#include "UiUi/Gestures/TapGestureRecognizer/TapGestureRecognizer.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Views/LiquidLens/LiquidLensView.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <unordered_map>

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
    public:
    bool styled = false;
    bool styledDark = false;
    bool iconsSet = false;
    ipr::Size thumbSize{};
    ipr::Point thumb0{}, thumb1{};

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

class StyledSegments final : public SegmentedControl {
    public:
    bool styled = false;
    bool styledDark = false;
    bool styledEnabled = true;
    ipr::Rect styledFrame{};
    std::vector<std::string> labels;
    std::vector<ipr::Rect> cachedFrames;
};

class CachedLabel final : public Label {
    public:
    bool configured = false;
    bool isParagraph = false;
    std::string cachedText;
    double cachedSize = 0;
    FontWeight cachedWeight = FontWeight::Medium;
    Color cachedColor = Color::clear();
    TextAlignment cachedAlignment = TextAlignment::Left;
    double cachedWidth = 0;
    double cachedHeight = 0;
};

class CachedImageView final : public ImageView {
    public:
    bool configured = false;
    Picture cachedPicture;
    Color cachedTint = Color::clear();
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
    if (fillsSet_ && rest_ == rest && hover_ == hover && press_ == press) return;
    fillsSet_ = true;
    rest_ = rest;
    hover_ = hover;
    press_ = press;
    fill(0);
}

void PressButton::setContent(const std::string &title, const Type &type, Color ink, Picture image, double padding,
                             double gap, bool leading) {
    const double radius = std::min(bounds().size.height / 2, 22.);
    if (configured_ && title_ == title && fontSize_ == type.size && weight_ == type.weight && ink_ == ink &&
        image_ == image && padding_ == padding && gap_ == gap && leading_ == leading && cornerRadius_ == radius)
        return;
    configured_ = true;
    title_ = title;
    fontSize_ = type.size;
    weight_ = type.weight;
    ink_ = ink;
    image_ = image;
    padding_ = padding;
    gap_ = gap;
    leading_ = leading;
    cornerRadius_ = radius;

    ButtonConfiguration config;
    config.style = ButtonConfiguration::Style::Plain;
    if (!title.empty()) config.title = title;
    config.fontSize = type.size;
    config.titleFont = font(type);
    config.contentInsets = {0, padding, 0, leading ? 0 : padding};
    config.imagePadding = config.title && image ? gap : 0;
    config.image = std::move(image);
    config.cornerRadius = radius;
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
    if (fillApplied_ && currentFill_ == next) return;
    fillApplied_ = true;
    currentFill_ = next;
    if (seconds <= 0) {
        View::performWithoutAnimation([&] { setBackgroundColor(next); });
        return;
    }
    View::animate(seconds, 0, {AnimationCurve::EaseOut}, [this, next] { setBackgroundColor(next); });
}

double textWidth(const std::string &value, const Type &type) {
    struct Key {
        std::string text;
        double size;
        FontWeight weight;
        bool operator==(const Key &) const = default;
    };
    struct KeyHash {
        size_t operator()(const Key &k) const {
            size_t h = std::hash<std::string>{}(k.text);
            h ^= std::hash<double>{}(k.size) + 0x9e3779b9 + (h << 6) + (h >> 2);
            h ^= std::hash<int>{}(int(k.weight)) + 0x9e3779b9 + (h << 6) + (h >> 2);
            return h;
        }
    };
    static std::unordered_map<Key, double, KeyHash> cache;
    const Key key{value, type.size, type.weight};
    if (auto it = cache.find(key); it != cache.end()) return it->second;
    if (cache.size() >= 256) cache.clear();
    static const auto ruler = std::make_shared<Label>();
    ruler->setFont(font(type));
    ruler->setText(value);
    const double width = std::ceil(ruler->intrinsicContentSize().width);
    cache.emplace(key, width);
    return width;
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
        slot.frames.pop_back();
        slot.themes.pop_back();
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
    auto label = place<CachedLabel>(parent, {at.x, at.y, width, type.line});
    if (!label->configured || label->isParagraph) {
        label->configured = true;
        label->isParagraph = false;
        label->setUserInteractionEnabled(false);
        label->setShouldAdaptToMaterials(false);
        label->setNumberOfLines(1);
        label->setLineBreakMode(LineBreakMode::TruncatingTail);
        label->cachedSize = 0;
        label->cachedColor = Color::clear();
        label->cachedText.clear();
    }
    if (label->cachedSize != type.size || label->cachedWeight != type.weight) {
        label->cachedSize = type.size;
        label->cachedWeight = type.weight;
        label->setFont(font(type));
    }
    if (label->cachedColor != color) {
        label->cachedColor = color;
        label->setTextColor(color);
    }
    if (label->cachedAlignment != alignment) {
        label->cachedAlignment = alignment;
        label->setTextAlignment(alignment);
    }
    if (label->cachedText != value || label->text() != value) {
        label->cachedText = value;
        label->setText(value);
    }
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
    static const auto ruler = std::make_shared<Label>();
    return wrap(*ruler, width, value, type, {});
}

double Form::paragraph(const Node &parent, ipr::Point at, double width, const std::string &value, const Type &type,
                       Color color) {
    auto label = place<CachedLabel>(parent, {at.x, at.y, width, type.line});
    const bool same = label->configured && label->isParagraph && label->cachedWidth == width &&
                      label->cachedText == value && label->cachedSize == type.size &&
                      label->cachedWeight == type.weight && label->cachedColor == color;
    double height = label->cachedHeight;
    if (!same) {
        if (!label->configured) {
            label->setUserInteractionEnabled(false);
            label->setShouldAdaptToMaterials(false);
        }
        label->configured = true;
        label->isParagraph = true;
        label->cachedWidth = width;
        label->cachedText = value;
        label->cachedSize = type.size;
        label->cachedWeight = type.weight;
        label->cachedColor = color;
        height = wrap(*label, width, value, type, color);
        label->cachedHeight = height;
    }
    const ipr::Rect full{at.x, at.y, width, height};
    auto &slot = slots_[parent];
    if (slot.frames[slot.used - 1] != full) {
        slot.frames[slot.used - 1] = full;
        label->setFrame(full);
    }
    return height;
}

std::shared_ptr<ImageView> Form::icon(const Node &parent, ipr::Point at, const Picture &picture, Color tint,
                                      double box) {
    auto view = place<CachedImageView>(parent, {at.x, at.y, box, box});
    if (!view->configured) {
        view->configured = true;
        view->setUserInteractionEnabled(false);
        view->setContentGravity(ipr::ContentGravity::Center);
    }
    if (view->cachedPicture != picture) {
        view->cachedPicture = picture;
        view->setImage(picture);
    }
    if (view->cachedTint != tint) {
        view->cachedTint = tint;
        view->setTintColor(tint);
    }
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
    if (button->isEnabled() != enabled) button->setEnabled(enabled);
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
    auto &slot = slots_[parent];
    auto &themeState = slot.themes[slot.used - 1];
    const bool created = themeState < 0;
    const int8_t wantedTheme = colors.dark ? 1 : 0;
    if (themeState != wantedTheme) {
        if (created) control->setOnTintColor(colors.on);
        control->layoutIfNeeded();
        paintOff(control);
        themeState = wantedTheme;
    }
    if (control->isEnabled() != enabled) control->setEnabled(enabled);
    if (control->isOn() != on) control->setOn(on, !created && bool(control->window()));
    control->setAction([change = std::move(change)](const auto &source) {
        change(std::static_pointer_cast<Switch>(source)->isOn());
    });
    targets.add(name, control);
}

void Form::segments(const Node &parent, ipr::Rect frame, const std::string &name, const std::vector<Choice> &choices,
                    const std::string &value, std::function<void(const std::string &)> change, bool enabled) {
    auto control = place<StyledSegments>(parent, frame);
    std::optional<size_t> selected;
    bool fresh = control->labels.size() != choices.size();
    for (size_t i = 0; i < choices.size(); ++i) {
        if (!fresh && control->labels[i] != choices[i].label) fresh = true;
        if (value == choices[i].value) selected = i;
    }
    if (fresh) {
        std::vector<Segment> items;
        items.reserve(choices.size());
        control->labels.clear();
        control->labels.reserve(choices.size());
        for (const auto &choice : choices) {
            items.push_back({choice.label, {}, true, 0});
            control->labels.push_back(choice.label);
        }
        control->setSegments(std::move(items));
        control->setPointerInteractionEnabled(true);
    }
    if (!control->isTracking() && control->selectedSegmentIndex() != selected)
        control->setSelectedSegmentIndex(selected, !fresh);
    if (control->isEnabled() != enabled) control->setEnabled(enabled);
    control->setAction([choices, change = std::move(change)](const auto &source) {
        const auto i = std::static_pointer_cast<SegmentedControl>(source)->selectedSegmentIndex();
        if (i && *i < choices.size()) change(choices[*i].value);
    });
    const bool restyle = fresh || !control->styled || control->styledDark != colors.dark ||
                         control->styledEnabled != enabled || control->styledFrame != frame;
    if (restyle) {
        control->layoutIfNeeded();
        if (fresh || !control->styled || control->styledDark != colors.dark) {
            paintPart(control, "SegmentedControlBackground", colors.well);
            control->liquidLensView()->setRestingBackgroundColor(colors.pill);
            control->liquidLensView()->setRestingShadow(kPillShadow);
        }
        if (fresh || !control->styled || control->styledDark != colors.dark || control->styledEnabled != enabled) {
            paintLabels(control, enabled ? colors.ink : colors.faint);
        }
        control->styled = true;
        control->styledDark = colors.dark;
        control->styledEnabled = enabled;
        control->styledFrame = frame;
        control->cachedFrames = control->segmentFrames();
    }
    const auto &frames = control->cachedFrames;
    for (size_t i = 0; i < choices.size() && i < frames.size(); ++i)
        targets.add(name + "/" + choices[i].label, control, midpoint(frames[i]));
}

void Form::slider(const Node &parent, ipr::Rect frame, const std::string &name, double fraction,
                  std::function<void(double)> change, bool enabled, bool continuous, const char *low,
                  const char *high) {
    auto slider = place<ShadedSlider>(parent, frame);
    if (!slider->styled) {
        auto tap = std::make_shared<TrackTap>();
        tap->addTarget(tap, &TrackTap::jump);
        slider->addGestureRecognizer(tap);
    }
    if (slider->isEnabled() != enabled) slider->setEnabled(enabled);
    if (!slider->styled || slider->styledDark != colors.dark) {
        slider->styled = true;
        slider->styledDark = colors.dark;
        slider->setMinimumTrackTintColor(colors.part);
        slider->setMaximumTrackTintColor(colors.rest);
        slider->setTintColor(colors.ink); // of the two symbols
    }
    if (low && !slider->iconsSet) {
        slider->iconsSet = true;
        slider->setMinimumValueImage(symbol(low, 14 / kCompact));
        slider->setMaximumValueImage(symbol(high, 14 / kCompact));
    }
    if (slider->isContinuous() != continuous) slider->setContinuous(continuous);
    if (!slider->isTracking() && std::abs(slider->value() - fraction) > .0001)
        slider->setValue(float(std::clamp(fraction, 0., 1.)));
    slider->setAction([change = std::move(change)](const auto &source) {
        change(std::static_pointer_cast<Slider>(source)->value());
    });
    const auto bsize = slider->bounds().size;
    if (slider->thumbSize != bsize) {
        slider->thumbSize = bsize;
        slider->thumb0 = thumbPoint(*slider, 0);
        slider->thumb1 = thumbPoint(*slider, 1);
    }
    targets.add(name + "/0%", slider, slider->thumb0);
    targets.add(name + "/100%", slider, slider->thumb1);
}

void Form::progress(const Node &parent, ipr::Rect frame, double fraction) {
    auto bar = place<ProgressView>(parent, frame);
    auto &slot = slots_[parent];
    auto &themeState = slot.themes[slot.used - 1];
    const int8_t wantedTheme = colors.dark ? 1 : 0;
    if (themeState != wantedTheme) {
        themeState = wantedTheme;
        bar->setProgressTintColor(colors.part);
        bar->setTrackTintColor(colors.rest);
    }
    if (std::abs(bar->progress() - fraction) > .0001) bar->setProgress(float(fraction), bar->progress() > 0);
}

void Form::busy(const Node &parent, ipr::Point center, bool active, bool large) {
    const double side = large ? 37 : 20;
    auto indicator = place<ActivityIndicatorView>(parent, {center.x - side / 2, center.y - side / 2, side, side});
    auto &slot = slots_[parent];
    auto &themeState = slot.themes[slot.used - 1];
    const int8_t wantedTheme = colors.dark ? 1 : 0;
    if (themeState != wantedTheme) {
        if (themeState < 0 && large) indicator->setActivityIndicatorViewStyle(ActivityIndicatorViewStyle::Large);
        themeState = wantedTheme;
        indicator->setColor(colors.sub);
    }
    if (active && !indicator->isAnimating()) indicator->startAnimating();
    if (!active && indicator->isAnimating()) indicator->stopAnimating();
}
} // namespace settings
