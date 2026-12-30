// One sheet of clear glass. What is connected comes first, then what the hand reaches for: light, sound, the
// screen, power and what arrived. Every line starts its picture at 24 and its name at 56, and ends 24 before the
// edge. Nothing is painted on the sheet; the lines lie on it directly, and lists open in place.
#include "os_shell/menus/control_center_panel.hpp"

#include "audio_outputs.hpp"
#include "kit.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include "Scene/ImageContent.h"
#include "Scene/ShapeLayer.h"
#include "UiUi/Application/Window.h"
#include "UiUi/Application/WindowScene.h"
#include "UiUi/Controllers/NavigationController/NavigationController.h"
#include "UiUi/Gestures/PanGestureRecognizer/PanGestureRecognizer.h"
#include "UiUi/Gestures/TapGestureRecognizer/TapGestureRecognizer.h"
#include "UiUi/Interactions/FlexInteraction/FlexInteraction.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Menus/ContextualAction/ContextualAction.h"
#include "UiUi/Text/StringLayout/StringLayout.h"
#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "UiUi/Views/BarButtonItem/BarButtonItem.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/CollectionViewCompositionalLayout/CollectionViewCompositionalLayout.h"
#include "UiUi/Views/CollectionViewDiffableDataSource/CollectionViewDiffableDataSource.h"
#include "UiUi/Views/CollectionViewListCell/CollectionViewListCell.h"
#include "UiUi/Views/ContentConfiguration/ContentConfiguration.h"
#include "UiUi/Views/NavigationBar/NavigationBar.h"
#include "UiUi/Views/SegmentedControl/SegmentedControl.h"
#include "UiUi/Views/Slider/Slider.h"
#include "UiUi/Views/Switch/Switch.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "UiUi/VisualEffects/GlassEffect.h"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace os_shell {
namespace {
namespace wl = uiui::wayland;
using namespace uiui;
using namespace std::chrono_literals;
using std::make_shared;
using std::shared_ptr;

constexpr int kWidth = 360, kHeight = 544;
constexpr double kRadius = 32;
constexpr double kEdge = 24, kName = 56, kEnd = kWidth - kEdge; // where pictures and names start, and values end
constexpr double kGlyph = 20;
constexpr double kBarTop = 8, kBar = 54, kFirst = 72; // the navigation bar, and the first line below it
constexpr double kBottom = 24;
constexpr double kSwitchWidth = 63, kSwitchHeight = 28;
constexpr int kBarGap = 12, kScreenEdge = 16; // to the bar, and to the end of the screen
constexpr double kIn = .16, kOut = .11, kTravel = 6;
constexpr auto kSpinnerDelay = 160ms; // work that is done sooner does not get a spinner

using Run = std::function<void()>;
enum class Page { Wifi, Bluetooth, Inbox, Audio, Power };

// ---- Color ----

Color rgb(int hex, float alpha = 1) {
    return {float((hex >> 16) & 255) / 255.f, float((hex >> 8) & 255) / 255.f, float(hex & 255) / 255.f, alpha};
}
Color adaptive(int light, int dark, float alpha = 1) {
    return Color::dynamic([=](const TraitCollection &traits) {
        return rgb(traits.userInterfaceStyle == UserInterfaceStyle::Dark ? dark : light, alpha);
    });
}
const Color ink = adaptive(0x201b18, 0xfff9f1);
const Color sub = adaptive(0x483c35, 0xe9dbcd);
const Color point = adaptive(0x8d3c1c, 0xffc297);
const Color danger = adaptive(0x942e39, 0xffbdbb);
const Color support = adaptive(0xe6dccd, 0x413933);
const Color switchOn = rgb(0xba4b21);
const Color track = adaptive(0x553528, 0xe7b189);
const Color thumb = adaptive(0xffffff, 0x201b18);
const Color groove = adaptive(0x201b18, 0xfff9f1, .19f);
const Color hovered = adaptive(0x201b18, 0xfff9f1, .05f);
const Color pressed = adaptive(0x201b18, 0xfff9f1, .09f);

// ---- Type ----

Font face(double size, FontWeight weight) {
    const char *name = weight == FontWeight::Semibold  ? "Pretendard-SemiBold"
                       : weight == FontWeight::Regular ? "Pretendard-Regular"
                                                       : "Pretendard-Medium";
    if (auto font = Font::named(name, size)) return *font;
    return Font::systemFont(size, weight);
}
struct Type {
    double size, line;
    FontWeight weight;
};
constexpr Type kMeta{13, 18, FontWeight::Medium}, kLabel{14, 20, FontWeight::Medium}, kStrong{14, 20, FontWeight::Semibold},
    kControl{15, 22, FontWeight::Medium}, kBody{15, 24, FontWeight::Regular}, kTitleName{16, 24, FontWeight::Semibold},
    kTitle{24, 32, FontWeight::Semibold};

template <class T = View, class... Args>
shared_ptr<T> place(View &parent, ipr::Rect frame, Args &&...args) {
    auto child = make_shared<T>(std::forward<Args>(args)...);
    if constexpr (requires { child->assemble(); }) child->assemble(); // what needs a view that is already shared
    child->setFrame(frame);
    parent.addSubview(child);
    return child;
}

double scaleOf(const View &view) {
    const double scale = view.traitCollection().displayScale;
    return scale > 0 ? scale : 1;
}

// ---- Ink that stays readable over anything ----

// One physical pixel around the very glyphs a view draws, for a backdrop nobody can vouch for: where the glass is
// quiet it melts into it, and where a stroke meets its own tone it keeps the stroke's edge.
class EdgeSource final : public ipr::ImageSource {
public:
    static constexpr size_t kPad = 2;
    explicit EdgeSource(shared_ptr<const ipr::ImageSource> glyphs) : glyphs_(std::move(glyphs)) {}

    ipr::Size pixelSize() const override {
        const auto size = glyphs_->pixelSize();
        return {std::ceil(size.width) + 2 * kPad, std::ceil(size.height) + 2 * kPad};
    }
    bool rasterizesOnOwningThread() const override { return glyphs_->rasterizesOnOwningThread(); }

    bool rasterize(size_t width, size_t height, ipr::Size size, std::vector<uint8_t> &pixels) const override {
        if (size != pixelSize() || double(width) < size.width || double(height) < size.height) return false;
        const auto w = size_t(size.width) - 2 * kPad, h = size_t(size.height) - 2 * kPad;
        std::vector<uint8_t> glyphs;
        if (!glyphs_->rasterize(w, h, glyphs_->pixelSize(), glyphs) || glyphs.size() < w * h * 4) return false;
        pixels.assign(width * height * 4, 0);
        for (size_t y = 0; y < h; ++y) {
            for (size_t x = 0; x < w; ++x) {
                const unsigned alpha = glyphs[(y * w + x) * 4 + 3];
                if (!alpha) continue;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const auto reach = uint8_t(dx && dy ? alpha * 2 / 3 : alpha);
                        uint8_t *out = &pixels[((y + kPad + size_t(dy)) * width + x + kPad + size_t(dx)) * 4];
                        if (reach > out[3]) out[0] = out[1] = out[2] = out[3] = reach;
                    }
                }
            }
        }
        return true;
    }

private:
    shared_ptr<const ipr::ImageSource> glyphs_;
};

// Shows the edge of `source`, which covers `frame` of the same parent pixel for pixel
void showEdge(ImageView &edge, const shared_ptr<const ipr::ImageSource> &source, ipr::Rect frame, double scale) {
    const double pad = double(EdgeSource::kPad) / scale;
    edge.setImage(source ? Image::fromSource(make_shared<EdgeSource>(source), scale)->withRenderingMode(ImageRenderingMode::AlwaysTemplate)
                         : nullptr);
    edge.setFrame({frame.origin.x - pad, frame.origin.y - pad, frame.size.width + 2 * pad, frame.size.height + 2 * pad});
}

class Words final : public View {
public:
    explicit Words(Type type = kLabel, const Color &color = ink, TextAlignment alignment = TextAlignment::Left) {
        setUserInteractionEnabled(false);
        edge_->setTintColor(support);
        edge_->setShouldAdaptToMaterials(false);
        label_->setShouldAdaptToMaterials(false);
        label_->setTextAlignment(alignment);
        setStyle(type, color);
    }
    void assemble() {
        addSubview(edge_);
        addSubview(label_);
    }

    void setStyle(Type type, const Color &color) {
        type_ = type;
        label_->setFont(face(type.size, type.weight));
        label_->setTextColor(color);
        setText(std::string(text_));
    }

    void setText(std::string text) {
        text_ = std::move(text);
        if (lines_ == 1) {
            label_->setText(text_);
        } else {
            ParagraphStyle paragraph;
            paragraph.alignment = label_->textAlignment();
            paragraph.lineBreakMode = LineBreakMode::TruncatingTail;
            paragraph.minimumLineHeight = paragraph.maximumLineHeight = type_.line;
            label_->setAttributedText(AttributedString(text_, {.font = {}, .foregroundColor = {}, .paragraphStyle = paragraph}));
        }
        setNeedsLayout();
    }

    // Every figure in a cell as wide as the widest, so a value does not move while it counts
    void setFigures(const std::string &text) {
        if (text == text_ && label_->attributedText()) return;
        text_ = text;
        const Font font = label_->font();
        const auto width = [&](const std::string &character) {
            return StringLayout::create(AttributedString(character, {.font = font, .foregroundColor = {}, .paragraphStyle = {}}), traitCollection())
                ->size().width;
        };
        if (figure_ == 0)
            for (char digit = '0'; digit <= '9'; ++digit) figure_ = std::max(figure_, width(std::string(1, digit)));
        AttributedString string;
        for (const char character : text) {
            const std::string one(1, character);
            const bool digit = character >= '0' && character <= '9';
            string.append(one, {.font = {}, .foregroundColor = {}, .paragraphStyle = {}, .kern = digit ? figure_ - width(one) : 0});
        }
        label_->setAttributedText(std::move(string));
        setNeedsLayout();
    }

    void setLines(size_t lines) {
        lines_ = lines;
        label_->setNumberOfLines(lines);
        setText(std::string(text_));
    }

    double heightFor(double width) const {
        if (text_.empty()) return 0;
        return lines_ == 1 ? type_.line : std::max(type_.line, label_->sizeThatFits({width, 0}).height);
    }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        label_->setFrame(bounds());
        label_->layoutIfNeeded();
        const auto content = std::dynamic_pointer_cast<ipr::ImageContent>(label_->layer()->content());
        const auto source = content ? content->source() : nullptr;
        if (source == shown_ && bounds() == shownBounds_) return;
        shown_ = source;
        shownBounds_ = bounds();
        showEdge(*edge_, source, bounds(), scaleOf(*this));
    }

    void traitCollectionDidChange(const TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    shared_ptr<ImageView> edge_ = make_shared<ImageView>();
    shared_ptr<Label> label_ = make_shared<Label>();
    shared_ptr<const ipr::ImageSource> shown_;
    ipr::Rect shownBounds_;
    Type type_ = kLabel;
    std::string text_;
    double figure_ = 0;
    size_t lines_ = 1;
};

class Mark final : public View {
public:
    enum class Side { Center, Right };
    explicit Mark(std::string_view name = {}, double points = kGlyph, const Color &color = ink, Side side = Side::Center)
        : points_(points), side_(side) {
        setUserInteractionEnabled(false);
        edge_->setTintColor(support);
        image_->setTintColor(color);
        edge_->setShouldAdaptToMaterials(false);
        image_->setShouldAdaptToMaterials(false);
        show(name);
    }
    void assemble() {
        addSubview(edge_);
        addSubview(image_);
    }

    void show(std::string_view name) {
        if (name == name_) return;
        name_ = name;
        stale_ = true;
        setNeedsLayout();
    }
    void setColor(const Color &color) { image_->setTintColor(color); }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        const double scale = scaleOf(*this);
        if (!stale_ && scale == scale_ && bounds() == shownBounds_) return;
        stale_ = false;
        scale_ = scale;
        shownBounds_ = bounds();
        const auto image = Image::systemNamed(name_, ImageSymbolConfiguration::withPointSize(points_, ImageSymbolWeight::Medium)
                                                         .applying(ImageSymbolConfiguration::withDisplayScale(scale)));
        image_->setImage(image);
        if (!image) return edge_->setImage(nullptr);
        const auto size = image->size();
        const auto snap = [scale](double value) { return std::round(value * scale) / scale; };
        const ipr::Rect frame{snap((bounds().size.width - size.width) * (side_ == Side::Right ? 1 : .5)),
                              snap((bounds().size.height - size.height) / 2), size.width, size.height};
        image_->setFrame(frame);
        showEdge(*edge_, image->source(), frame, scale);
    }

    void traitCollectionDidChange(const TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    shared_ptr<ImageView> edge_ = make_shared<ImageView>(), image_ = make_shared<ImageView>();
    std::string name_;
    double points_, scale_ = 0;
    Side side_;
    bool stale_ = true;
    ipr::Rect shownBounds_;
};

// ---- What answers to the pointer and the keyboard ----

// A line across the sheet, or a small round button. Its fill is there only under the pointer, and what is written on
// it never dims. The keyboard's place is a ring outside of it.
class Target final : public Button {
public:
    static shared_ptr<Target> line(View &parent, ipr::Rect frame, Run action = {}) {
        auto target = place<Target>(parent, frame);
        target->inset_ = {12, 2};
        target->radius_ = 12;
        target->finish(std::move(action));
        return target;
    }

    static shared_ptr<Target> round(View &parent, ipr::Rect frame, std::string_view symbol, double points, Run action) {
        auto target = place<Target>(parent, frame);
        target->radius_ = std::min(frame.size.width, frame.size.height) / 2;
        target->finish(std::move(action));
        target->mark = place<Mark>(*target, target->bounds(), symbol, points);
        auto flex = make_shared<FlexInteraction>();
        flex->setPreferredActivationMode(FlexActivationMode::OnContact);
        flex->setPreferredVariant(FlexVariant::Small);
        flex->setGlowEnabled(false);
        target->addInteraction(flex);
        return target;
    }

    void run(Run action) {
        active_ = bool(action);
        setAction([run = std::move(action)](const auto &) { if (run) run(); });
        setUserInteractionEnabled(active_ || keepsInput);
        if (!active_) over_ = false;
        refresh(0);
    }

    void setFocused(bool focused) {
        if (focused == bool(ring_)) return;
        if (!focused) {
            ring_->removeFromSuperview();
            ring_.reset();
            return;
        }
        ring_ = place(*this, {});
        ring_->setUserInteractionEnabled(false);
        ring_->layer()->addSublayer(outline_);
        outline_->setFills(false);
        outline_->setStroke(ipr::path::StrokeStyle{.width = 2});
        colorRing();
        setNeedsLayout();
    }

    bool keepsInput = false; // for controls that lie on a line without an action of its own
    shared_ptr<Mark> mark;

    std::optional<PointerStyle> pointerInteractionStyleForRegion(PointerInteraction &, const shared_ptr<PointerRegion> &) override {
        return PointerStyle::systemPointerStyle(); // neither lifted nor enlarged
    }
    void pointerInteractionWillEnterRegion(PointerInteraction &, const shared_ptr<PointerRegion> &, PointerInteractionAnimator &) override {
        over_ = active_;
        refresh(.08);
    }
    void pointerInteractionWillExitRegion(PointerInteraction &, const shared_ptr<PointerRegion> &, PointerInteractionAnimator &) override {
        over_ = false;
        refresh(.11);
    }

protected:
    void stateDidChange() override {
        Button::stateDidChange();
        refresh(isHighlighted() ? 0 : .11);
    }

    void layoutSubviews() override {
        Button::layoutSubviews();
        if (!fill_) return;
        const auto size = bounds().size;
        fill_->setFrame({inset_.x, inset_.y, size.width - 2 * inset_.x, size.height - 2 * inset_.y});
        if (!ring_) return;
        // Two points of room, then a line of two
        const ipr::Rect ring{0, 0, size.width - 2 * inset_.x + 6, size.height - 2 * inset_.y + 6};
        ring_->setFrame({inset_.x - 3, inset_.y - 3, ring.size.width, ring.size.height});
        outline_->setFrame(ring);
        outline_->setPath(ipr::Path::roundedRectangle(ring, radius_ + 3).data());
    }

    void traitCollectionDidChange(const TraitCollection &previous) override {
        Button::traitCollectionDidChange(previous);
        if (ring_) colorRing();
    }

private:
    void finish(Run action) {
        fill_ = place(*this, {});
        fill_->setUserInteractionEnabled(false);
        fill_->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
        fill_->layer()->setCornerRadius(radius_);
        setPointerInteractionEnabled(true);
        run(std::move(action));
    }

    void colorRing() { outline_->setStrokeColor(point.components(traitCollection())); }

    void refresh(double seconds) {
        if (!fill_) return;
        const Color &color = active_ && isHighlighted() ? pressed : over_ ? hovered : Color::clear();
        if (seconds <= 0) return fill_->setBackgroundColor(color);
        View::animate(seconds, 0, AnimationOptions(AnimationCurve::EaseOut, 1, true, false, false, true),
                      [this, color] { fill_->setBackgroundColor(color); });
    }

    shared_ptr<View> fill_, ring_;
    shared_ptr<ipr::ShapeLayer> outline_ = make_shared<ipr::ShapeLayer>();
    ipr::Point inset_;
    double radius_ = 0;
    bool active_ = false, over_ = false;
};

shared_ptr<Switch> makeSwitch(View &parent, double x, double height, std::function<void(bool)> changed) {
    auto view = place<Switch>(parent, {x, (height - kSwitchHeight) / 2, kSwitchWidth, kSwitchHeight});
    view->setOnTintColor(switchOn);
    view->addAction([run = std::move(changed)](const auto &sender) { run(std::static_pointer_cast<Switch>(sender)->isOn()); },
                    ControlEvent::ValueChanged);
    return view;
}

shared_ptr<Mark> chevron(View &parent, double height) {
    return place<Mark>(parent, {kEnd - 12, 0, 12, height}, "chevron.forward", 12, sub, Mark::Side::Right);
}

// UiUi's slider with its own lens. A press on the bare track goes there as well, which its public interface leaves
// out for a mouse, and a hand that rested before it let go does not throw the value.
class LevelSlider final : public Slider {
public:
    void prepare() {
        const auto self = std::static_pointer_cast<LevelSlider>(shared_from_this());
        for (const auto &gesture : gestureRecognizers()) {
            if (auto pan = std::dynamic_pointer_cast<PanGestureRecognizer>(gesture)) {
                pan_ = pan;
                pan->addTarget(self, &LevelSlider::moved);
                break;
            }
        }
        auto tap = make_shared<TapGestureRecognizer>();
        tap->addTarget(self, &LevelSlider::jump);
        addGestureRecognizer(tap);
    }

    float settledValue() {
        const auto pan = pan_.lock();
        if (pan && pan->state() == GestureState::Ended && lastMove_ && wl::monotonicSeconds() - *lastMove_ > .16) setValue(held_);
        return value();
    }

private:
    void moved(PanGestureRecognizer &pan) {
        if (pan.state() == GestureState::Began || pan.state() == GestureState::Changed) {
            held_ = value();
            lastMove_ = wl::monotonicSeconds();
        } else {
            lastMove_.reset();
        }
    }

    void jump(TapGestureRecognizer &tap) {
        const auto at = tap.locationInView(shared_from_this());
        const auto rail = trackRectForBounds(bounds());
        if (!at || isTracking() || !isEnabled() || rail.size.width <= 0) return;
        const double along = std::clamp((at->x - rail.origin.x) / rail.size.width, 0., 1.);
        setValue(float(minimumValue() + along * (maximumValue() - minimumValue())), true);
        sendActionsForControlEvents(ControlEvent::ValueChanged);
    }

    std::weak_ptr<PanGestureRecognizer> pan_;
    std::optional<double> lastMove_;
    float held_ = 0;
};

// ---- The lists ----

struct Entry {
    enum class Kind { Row, Toggle, Message, Notice };
    Kind kind = Kind::Row;
    std::string id, title, detail, value, symbol;
    shared_ptr<const Image> picture;
    bool active = false, failed = false, busy = false, on = false;
    Run choose, remove;
    std::function<void(bool)> change;
};

// What one line of a list shows. The list cell keeps its own sizing, swiping and reuse.
class EntryConfiguration final : public ContentConfiguration {
public:
    explicit EntryConfiguration(Entry entry) : entry(std::move(entry)) {}
    shared_ptr<View> makeContentView() const override;
    shared_ptr<const ContentConfiguration> updated(const CellConfigurationState &) const override {
        return make_shared<EntryConfiguration>(*this);
    }
    Entry entry;
};

class EntryView final : public View, public ContentView {
public:
    void build() {
        line_ = Target::line(*this, {0, 0, kWidth, 56});
        line_->keepsInput = true;
        mark_ = place<Mark>(*line_, {});
        picture_ = place<ImageView>(*line_, {});
        picture_->setContentGravity(ipr::ContentGravity::ResizeAspect);
        picture_->setUserInteractionEnabled(false);
        picture_->setClipsToBounds(true);
        picture_->layer()->setCornerRadius(6);
        above_ = place<Words>(*line_, {}, kMeta, sub);
        title_ = place<Words>(*line_, {});
        detail_ = place<Words>(*line_, {});
        value_ = place<Words>(*line_, {}, kLabel, sub, TextAlignment::Right);
        check_ = place<Mark>(*line_, {}, "checkmark", 16, point, Mark::Side::Right);
        spinner_ = place<ActivityIndicatorView>(*line_, {});
        spinner_->setHidesWhenStopped(true);
        spinner_->setColor(ink);
        spinner_->stopAnimating();
    }

    shared_ptr<const ContentConfiguration> configuration() const override { return configuration_; }
    bool supportsConfiguration(const ContentConfiguration &other) const override {
        return dynamic_cast<const EntryConfiguration *>(&other) != nullptr;
    }

    void setConfiguration(shared_ptr<const ContentConfiguration> next) override {
        configuration_ = std::dynamic_pointer_cast<const EntryConfiguration>(next);
        if (!configuration_) return;
        const Entry &entry = configuration_->entry;
        const bool notice = entry.kind == Entry::Kind::Notice, message = entry.kind == Entry::Kind::Message;
        line_->run(entry.choose);
        mark_->show(entry.symbol);
        mark_->setHidden(entry.symbol.empty() || entry.picture);
        picture_->setImage(entry.picture);
        picture_->setHidden(!entry.picture);
        above_->setText(notice ? entry.value : "");
        title_->setLines(message ? 0 : 2);
        title_->setStyle(message ? kBody : notice || entry.active ? kTitleName : kControl, message ? sub : ink);
        title_->setText(entry.title);
        detail_->setLines(0);
        detail_->setStyle(notice ? kBody : kLabel, entry.failed ? danger : notice ? ink : sub);
        detail_->setText(entry.detail);
        value_->setText(notice || entry.busy || entry.active ? "" : entry.value);
        check_->setHidden(!entry.active || entry.busy || notice);
        if (entry.busy != spinner_->isAnimating()) entry.busy ? spinner_->startAnimating() : spinner_->stopAnimating();
        if (entry.change && !toggle_) {
            toggle_ = makeSwitch(*line_, kEnd - kSwitchWidth, 56, [this](bool on) {
                if (configuration_ && configuration_->entry.change) configuration_->entry.change(on);
            });
        }
        if (toggle_) {
            toggle_->setHidden(!entry.change);
            if (toggle_->isOn() != entry.on) toggle_->setOn(entry.on, window() != nullptr);
        }
        if (entry.remove && !remove_) remove_ = Target::round(*line_, {}, "xmark", 13, {});
        if (remove_) {
            remove_->setHidden(!entry.remove);
            remove_->run(entry.remove);
        }
        setNeedsLayout();
    }

    void setFocused(bool focused) { line_->setFocused(focused); }

    ipr::Size sizeThatFits(ipr::Size size) const override { return {size.width, arrange(false)}; }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        arrange(true);
    }

private:
    double arrange(bool apply) const {
        if (!configuration_) return 56;
        const Entry &entry = configuration_->entry;
        const bool notice = entry.kind == Entry::Kind::Notice;
        const double x = entry.symbol.empty() && !entry.picture ? kEdge : kName;
        const double titleEnd = notice ? kEnd - 40 : entry.change ? kEnd - kSwitchWidth - 12 : entry.active || entry.busy ? kEnd - 28
                                : entry.value.empty() ? kEnd : kEnd - 52;
        const double above = above_->heightFor(titleEnd - x), title = title_->heightFor(titleEnd - x),
                     detail = detail_->heightFor((notice ? kEnd : titleEnd) - x);
        const double text = above + title + detail;
        const double height = std::max(notice ? 0. : entry.kind == Entry::Kind::Message ? 48. : 56., std::ceil(text + (notice ? 22 : 12)));
        if (!apply) return height;
        double y = std::floor((height - text) / 2);
        const double first = y;
        line_->setFrame({0, 0, kWidth, height});
        above_->setFrame({x, y, titleEnd - x, above});
        y += above;
        title_->setFrame({x, y, titleEnd - x, title});
        y += title;
        detail_->setFrame({x, y, (notice ? kEnd : titleEnd) - x, detail});
        // A single line has its picture in the middle, a paragraph beside its first words
        const double middle = notice ? first + above + title_->heightFor(1e6) / 2 : height / 2;
        const double beside = notice ? first + 21 : middle;
        mark_->setFrame({kEdge, beside - kGlyph / 2, kGlyph, kGlyph});
        picture_->setFrame({kEdge - 2, beside - 12, 24, 24});
        value_->setFrame({kEnd - 48, 0, 48, height});
        check_->setFrame({kEnd - 20, 0, 20, height});
        spinner_->setFrame({kEnd - 20, height / 2 - 10, 20, 20});
        if (toggle_) toggle_->setFrame({kEnd - kSwitchWidth, (height - kSwitchHeight) / 2, kSwitchWidth, kSwitchHeight});
        if (remove_) remove_->setFrame({kEnd - 26, 2, 36, 36});
        return height;
    }

    shared_ptr<const EntryConfiguration> configuration_;
    shared_ptr<Target> line_, remove_;
    shared_ptr<Mark> mark_, check_;
    shared_ptr<ImageView> picture_;
    shared_ptr<Words> above_, title_, detail_, value_;
    shared_ptr<ActivityIndicatorView> spinner_;
    shared_ptr<Switch> toggle_;
};

shared_ptr<View> EntryConfiguration::makeContentView() const {
    auto view = make_shared<EntryView>();
    view->build();
    view->setConfiguration(make_shared<EntryConfiguration>(*this));
    return view;
}

shared_ptr<BarButtonItem> barItem(const shared_ptr<View> &view) {
    auto item = make_shared<BarButtonItem>();
    item->setCustomView(view);
    item->setHidesSharedBackground(true); // the sheet is the only glass here
    return item;
}

shared_ptr<View> barView(double width) {
    auto view = make_shared<View>();
    view->setFrame({0, 0, width, 40});
    return view;
}

// A list in the place of the first page. Its lines carry the identifiers of the services.
struct Detail {
    using Source = CollectionViewDiffableDataSource<int, std::string>;
    explicit Detail(Page kind) : page(kind) {}

    void build(const shared_ptr<Detail> &self, const std::string &name, Run back) {
        auto item = controller->navigationItem();
        item->setHidesBackButton(true);
        item->setLargeTitleDisplayMode(LargeTitleDisplayMode::Never);
        auto leading = barView(200);
        Target::round(*leading, {-10, 0, 40, 40}, "chevron.backward", 17, std::move(back));
        place<Words>(*leading, {kName - kEdge, 0, 168, 40}, kTitle)->setText(name);
        item->setLeftBarButtonItem(barItem(leading));

        const std::weak_ptr<Detail> weak = self;
        CollectionLayoutListConfiguration layout(CollectionLayoutListAppearance::Plain);
        layout.showsSeparators = false;
        layout.backgroundColor = Color::clear();
        layout.trailingSwipeActionsConfigurationProvider = [weak](const IndexPath &path) -> std::optional<SwipeActionsConfiguration> {
            const auto detail = weak.lock();
            const Entry *entry = detail ? detail->at(path.item) : nullptr;
            if (!entry || !entry->remove) return std::nullopt;
            auto action = make_shared<ContextualAction>(
                ContextualActionStyle::Destructive, "지우기",
                [remove = entry->remove](ContextualAction &, View &, ContextualAction::Completion done) {
                    done(true);
                    remove();
                });
            action->backgroundColor = rgb(0x942e39);
            return SwipeActionsConfiguration{.actions = {action}, .performsFirstActionWithFullSwipe = false};
        };
        auto root = controller->view();
        list = place<CollectionView>(*root, root->bounds(), CollectionViewCompositionalLayout::list(layout));
        list->setBackgroundColor(Color::clear());
        list->setAllowsSelection(false);
        list->setDelaysContentTouches(false);
        list->setShowsHorizontalScrollIndicator(false);
        list->setContentInset({kFirst - kBarTop - kBar, 0, kBottom, 0});
        list->topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
        controller->setContentScrollView(list, ScreenEdge::Top);
        CollectionView::CellRegistration<CollectionViewListCell, std::string> cells(
            [weak](CollectionViewListCell &cell, const IndexPath &path, const std::string &id) {
                const auto detail = weak.lock();
                if (!detail || !detail->entries.contains(id)) return;
                cell.setBackgroundConfiguration(BackgroundConfiguration::clear());
                cell.setContentConfiguration(make_shared<EntryConfiguration>(detail->entries.at(id)));
                if (auto view = std::dynamic_pointer_cast<EntryView>(cell.contentView())) view->setFocused(detail->focus == int(path.item));
            });
        source = Source::make(list, [cells](CollectionView &view, const IndexPath &path, const std::string &id) -> shared_ptr<CollectionViewCell> {
            return view.dequeueConfiguredReusableCell(cells, path, id);
        });

        spinner = make_shared<ActivityIndicatorView>();
        spinner->setHidesWhenStopped(true);
        spinner->setColor(ink);
        spinner->stopAnimating();
    }

    const Entry *at(size_t index) const { return index < order.size() ? &entries.at(order[index]) : nullptr; }

    void show(std::vector<Entry> items) {
        std::vector<std::string> next;
        entries.clear();
        for (auto &item : items) {
            next.push_back(item.id);
            entries.insert_or_assign(item.id, std::move(item));
        }
        const bool same = next == order, first = order.empty();
        order = std::move(next);
        focus = std::min(focus, int(order.size()) - 1);
        typename Source::Snapshot snapshot;
        snapshot.appendSections({0});
        snapshot.appendItems(order, 0);
        if (same) snapshot.reconfigureItems(order);
        source->apply(snapshot, false);
        // What stayed in its place may say something else now
        if (!same && !first) {
            auto again = source->snapshot();
            again.reconfigureItems(order);
            source->apply(again, false);
        }
    }

    void setBusy(bool value) {
        if (value == spinner->isAnimating()) return;
        value ? spinner->startAnimating() : spinner->stopAnimating();
        if (refresh) refresh->setHidden(value);
    }

    void moveFocus(int next) {
        if (order.empty()) return;
        next = std::clamp(next, 0, int(order.size()) - 1);
        for (const int index : {focus, next}) {
            const auto cell = index >= 0 ? list->cellForItemAtIndexPath(IndexPath(size_t(index), 0)) : nullptr;
            if (auto view = cell ? std::dynamic_pointer_cast<EntryView>(cell->contentView()) : nullptr) view->setFocused(index == next);
        }
        focus = next;
        if (const auto attributes = list->layoutAttributesForItemAtIndexPath(IndexPath(size_t(next), 0)))
            list->scrollRectToVisible(attributes->frame(), false);
    }

    const Page page;
    shared_ptr<ViewController> controller = make_shared<ViewController>();
    shared_ptr<CollectionView> list;
    shared_ptr<Source> source;
    shared_ptr<ActivityIndicatorView> spinner;
    shared_ptr<Target> refresh, clear;
    std::map<std::string, Entry> entries;
    std::vector<std::string> order;
    std::vector<menus::DetailRow> rows;
    std::string failure, needsPassword, connecting;
    int focus = -1;
    unsigned request = 0;
    bool busy = false;
};

shared_ptr<const Image> imageOf(const os_services::ImagePtr &pixels, double scale) {
    return pixels && !pixels->empty() ? menus::imageFromRgba(*pixels, scale) : nullptr;
}

// A line of the first page and what the keyboard does on it
struct Line {
    shared_ptr<Target> view;
    double height = 0, gap = 0; // and the space above it
    bool shown = true;
    Run enter, space;
    std::function<void(int)> adjust;
};
enum LineIndex {
    WifiLine, BluetoothLine, BrightnessLine, VolumeLine, OutputLine, ThemeLine, BatteryLine, NoticesLine, QuietLine, SessionLine,
    MediaLine, kLines
};

struct ConnectionLine {
    shared_ptr<Mark> mark, arrow;
    shared_ptr<Words> title, detail;
    shared_ptr<Switch> toggle;
};
struct LevelLine {
    shared_ptr<LevelSlider> slider;
    shared_ptr<Words> value;
};
} // namespace

struct ControlCenterPanel::Impl {
    explicit Impl(ShellContext &context) : context_(context) {}

    ~Impl() {
        connections_.clear();
        endPage();
        lifetime_.reset();
        busyTimer_.reset();
        goneTimer_.reset();
        surface_.reset();
    }

    os_services::SystemControlService *system() const { return context_.services.system; }
    os_services::NotificationService *notifications() const { return context_.services.notifications; }
    os_services::MprisService *media() const { return context_.services.mpris; }
    bool visible() const { return surface_ && surface_->isPresented() && !leaving_; }

    // Beside the bar, with the system's distances to it and to the screen's edges
    wl::LayerConfig placement() const {
        const auto prefs = system() ? system()->barPrefs() : os_services::BarPrefs{};
        auto config = menus::besideBar(wl::panels::controlCenter({kWidth, kHeight}), prefs, false);
        const int32_t gap = kBarGap + menus::barClearance(prefs);
        auto &margins = config.margins;
        if (prefs.edge == "top") margins.top = gap, margins.right = kScreenEdge;
        else if (prefs.edge == "left") margins.left = gap, margins.bottom = kScreenEdge;
        else if (prefs.edge == "right") margins.right = gap, margins.bottom = kScreenEdge;
        else margins.bottom = gap, margins.right = kScreenEdge;
        return config;
    }

    // ---- The surface ----

    void makeSurface() {
        surface_ = std::make_unique<menus::PanelSurface>(context_, placement(), [this](View &content) {
            glass_ = place<VisualEffectView>(content, {0, 0, kWidth, kHeight}, GlassEffect::effectWithStyle(GlassEffectStyle::Regular));
            glass_->setContinuousCornerRadius(kRadius);
        }, std::nullopt);
        busyTimer_ = std::make_unique<wl::Timer>(context_.app.loop(), [this] { showBusy(); });
        goneTimer_ = std::make_unique<wl::Timer>(context_.app.loop(), [this] { gone(); });
        auto &host = surface_->host();
        host.setGlassProfile(glass_, wl::GlassProfile::Regular);
        host.setAdaptiveAppearance(true);
        // The controls want real hovers, and the pointer on the screen is the compositor's
        host.windowScene()->setPlatformPointerHovers(true);
        host.windowScene()->setDrawsPointer(false);
        host.windowScene()->setPointerLocked(false);
        if (appearance_) surface_->setAppearance(*appearance_);
        host.setKeyHandler([this](const wl::KeyInput &key) { return keyPressed(key); });
        surface_->onClosed = [this] {
            leaving_ = false;
            endPage();
        };
        surface_->onHidden = [this] { resetNavigation(); };

        // Lines that scroll past end at the sheet's own corners
        body_ = place(*glass_->contentView(), {0, 0, kWidth, kHeight});
        body_->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
        body_->layer()->setCornerRadius(kRadius);
        body_->setClipsToBounds(true);
        home_ = make_shared<ViewController>();
        nav_ = make_shared<NavigationController>();
        auto root = host.contentWindow()->rootViewController();
        root->addChild(nav_);
        nav_->view()->setFrame({0, kBarTop, kWidth, kHeight - kBarTop});
        nav_->navigationBar()->setTintColor(ink);
        buildHome();
        nav_->setViewControllers({home_});
        body_->addSubview(nav_->view());
        nav_->didMoveToParent(root);
        observe();
    }

    void open() {
        if (visible()) return;
        if (!surface_) makeSurface();
        goneTimer_->stop();
        surface_->setConfig(placement());
        resetNavigation();
        setFocus(-1);
        errors_ = {};
        if (system()) system()->refresh();
        updateConnections();
        updateLevels();
        updatePower();
        updateMedia();
        layoutHome(false);
        scroll_->setContentOffset(scroll_->minimumContentOffset());
        readOutputs();
        const bool turning = std::exchange(leaving_, false);
        if (!turning) View::performWithoutAnimation([this] { stand(false); });
        surface_->present();
        if (turning) surface_->setInputRegion(std::nullopt);
        animate(kIn, true);
    }

    void close() {
        if (!visible()) return;
        endPage();
        leaving_ = true;
        // The keyboard and the pointer are free at once
        auto config = surface_->config();
        config.keyboard = wl::KeyboardInteractivity::None;
        surface_->host().surface().setLayerConfig(config);
        surface_->host().surface().setInputRegion(std::vector<wl::Rect>{});
        goneTimer_->start(400ms); // a sleeping screen sends no frames to end the fade
        animate(kOut, false);
    }

    void stand(bool there) {
        const bool below = surface_->config().anchors & wl::AnchorBottom;
        glass_->setAlpha(there ? 1 : 0);
        body_->setTransform(there ? ipr::Transform3D::identity : ipr::Transform3D::translation(0, below ? kTravel : -kTravel));
    }

    void animate(double seconds, bool there) {
        const unsigned turn = ++turn_;
        View::animate(seconds, 0, AnimationOptions(AnimationCurve::EaseOut, 1, true, false, false, true), [this, there] { stand(there); },
                      [this, there, turn, life = std::weak_ptr(lifetime_)](bool) {
                          if (life.expired() || there || turn != turn_) return;
                          goneTimer_->start(1ns); // not while a frame is being made
                      });
    }

    void gone() {
        if (!leaving_) return;
        leaving_ = false;
        surface_->hideNow();
    }

    void observe() {
        if (auto *s = system()) {
            const auto levels = [this] { if (visible()) updateLevels(); };
            const auto power = [this] {
                if (!visible()) return;
                updatePower();
                if (on(Page::Power)) showProfiles();
            };
            connections_.on(s->brightnessChanged, levels);
            connections_.on(s->audioChanged, levels);
            connections_.on(s->themeChanged, levels);
            connections_.on(s->batteryChanged, power);
            connections_.on(s->powerProfileChanged, power);
            connections_.on(s->networkChanged, [this] {
                if (!visible()) return;
                errors_[0].clear();
                const bool before = std::exchange(networkOn_, system()->network().wifiEnabled);
                updateConnections();
                if (on(Page::Wifi) && (before != networkOn_ || !detail_->busy)) reload(false);
            });
            connections_.on(s->bluetoothChanged, [this] {
                if (!visible()) return;
                errors_[1].clear();
                updateConnections();
                if (on(Page::Bluetooth) && !detail_->busy) reload(false);
            });
            connections_.on(s->failed, [this](const std::string &reason) {
                if (!visible()) return;
                const bool wifi = reason.find("radio wifi") != std::string::npos;
                if (!wifi && !reason.starts_with("bluetoothctl power")) return;
                errors_[wifi ? 0 : 1] = "바꾸지 못했어요. 권한을 확인해 주세요";
                updateConnections();
            });
        }
        if (media()) connections_.on(media()->changed, [this] { if (visible()) updateMedia(); });
        if (notifications()) connections_.on(notifications()->changed, [this] {
            if (!visible()) return;
            updateNotices();
            if (on(Page::Inbox)) showNotices();
        });
    }

    void settings() {
        close();
        if (context_.actions.openSettings) context_.actions.openSettings();
    }

    void session() {
        close();
        if (context_.actions.togglePanel) context_.actions.togglePanel(PanelId::SessionMenu);
    }

    // ---- The first page ----

    Target &addLine(LineIndex index, double height, double gap, Run enter = {}) {
        auto &line = lines_[index];
        line.height = height;
        line.gap = gap;
        line.enter = enter;
        line.view = Target::line(*scroll_, {0, 0, kWidth, height}, {});
        line.view->keepsInput = true;
        line.view->run(std::move(enter));
        return *line.view;
    }

    void buildHome() {
        auto item = home_->navigationItem();
        item->setLargeTitleDisplayMode(LargeTitleDisplayMode::Never);
        auto title = barView(200);
        place<Words>(*title, {0, 0, 200, 40}, kTitle)->setText("제어 센터");
        item->setLeftBarButtonItem(barItem(title));
        auto end = barView(40);
        settings_ = Target::round(*end, {10, 0, 40, 40}, "gearshape", 20, [this] { settings(); });
        item->setRightBarButtonItem(barItem(end));

        auto &root = *home_->view();
        scroll_ = place<ScrollView>(root, {0, 0, kWidth, kHeight - kBarTop});
        scroll_->setShowsHorizontalScrollIndicator(false);
        scroll_->setDelaysContentTouches(false);
        scroll_->topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
        home_->setContentScrollView(scroll_, ScreenEdge::Top);

        const auto connection = [this](LineIndex index, Page page, double gap) {
            auto &row = addLine(index, 56, gap, [this, page] { show(page); });
            auto &view = links_[index];
            view.mark = place<Mark>(row, {kEdge, 18, kGlyph, kGlyph});
            view.title = place<Words>(row, {kName, 6, 176, 24}, kTitleName);
            view.detail = place<Words>(row, {kName, 30, 176, 20}, kLabel, sub);
            view.toggle = makeSwitch(row, 240, 56, [this, page](bool enabled) { setService(page, enabled); });
            view.arrow = chevron(row, 56);
            lines_[index].space = [this, index, page] { if (links_[index].toggle->isEnabled()) setService(page, !links_[index].toggle->isOn()); };
        };
        connection(WifiLine, Page::Wifi, kFirst - kBarTop - kBar);
        connection(BluetoothLine, Page::Bluetooth, 0);

        const auto level = [this](LineIndex index, double gap, float least, std::function<void(double)> change) {
            auto &row = addLine(index, 48, gap);
            auto &view = levels_[index - BrightnessLine];
            view.slider = place<LevelSlider>(row, {64, 0, 208, 48});
            view.slider->setMinimumValue(least);
            view.slider->setMinimumTrackTintColor(track);
            view.slider->setMaximumTrackTintColor(groove);
            view.slider->setThumbTintColor(thumb);
            view.slider->prepare();
            view.slider->addAction([this, index, change](const auto &sender) {
                const double value = std::static_pointer_cast<LevelSlider>(sender)->settledValue();
                levels_[index - BrightnessLine].value->setFigures(percent(value));
                change(value);
            }, ControlEvent::ValueChanged);
            view.value = place<Words>(row, {288, 0, 48, 48}, kStrong, ink, TextAlignment::Right);
            lines_[index].adjust = [this, index, least, change](int step) {
                const double now = index == BrightnessLine ? system()->brightness().value : system()->audio().volume;
                change(std::clamp(now + step * .05, double(least), 1.));
            };
            return &row;
        };
        auto *light = level(BrightnessLine, 20, .05f, [this](double value) { if (system()) system()->setBrightness(value); });
        place<Mark>(*light, {kEdge, 14, kGlyph, kGlyph}, "sun.max.fill");
        auto *sound = level(VolumeLine, 4, 0, [this](double value) { if (system()) system()->setVolume(value); });
        mute_ = Target::round(*sound, {kEdge - 10, 4, 40, 40}, "speaker.wave.2.fill", kGlyph, [this] { if (system()) system()->toggleMute(); });
        lines_[VolumeLine].space = [this] { if (system()) system()->toggleMute(); };

        const auto named = [this](LineIndex index, double height, double gap, std::string_view symbol, Run enter, Type type = kControl) {
            auto &row = addLine(index, height, gap, std::move(enter));
            marks_[index] = place<Mark>(row, {kEdge, (height - kGlyph) / 2, kGlyph, kGlyph}, symbol);
            names_[index] = place<Words>(row, {kName, 0, 176, height}, type);
            return &row;
        };
        auto *output = named(OutputLine, 40, 0, "speaker.wave.2.fill", [this] { show(Page::Audio); });
        names_[OutputLine]->setFrame({kName, 0, 252, 40});
        names_[OutputLine]->setText("소리 출력");
        chevron(*output, 40);

        auto *theme = named(ThemeLine, 48, 20, "circle.lefthalf.filled", {});
        names_[ThemeLine]->setFrame({kName, 0, 140, 48});
        theme_ = place<SegmentedControl>(*theme, {kEnd - 128, 8, 128, 32});
        const auto picture = [](const char *name) {
            return Image::systemNamed(name, ImageSymbolConfiguration::withPointSize(16, ImageSymbolWeight::Medium));
        };
        theme_->setSegments({Segment{"밝게", picture("sun.max.fill")}, Segment{"어둡게", picture("moon.fill")}});
        theme_->addAction([this](const auto &) {
            if (const auto selected = theme_->selectedSegmentIndex(); system() && selected) system()->setLightMode(*selected == 0);
        }, ControlEvent::ValueChanged);
        lines_[ThemeLine].adjust = [this](int step) { if (system()) system()->setLightMode(step < 0); };

        auto *battery = named(BatteryLine, 56, 0, "battery.100", {}, kControl);
        names_[BatteryLine]->setFrame({kName, 7, 176, 22});
        energy_ = place<Words>(*battery, {kName, 29, 176, 20}, kLabel, sub);
        profile_ = place<Words>(*battery, {232, 0, 84, 56}, kLabel, sub, TextAlignment::Right);
        profileArrow_ = chevron(*battery, 56);

        auto *notices = named(NoticesLine, 40, 12, "bell", [this] { show(Page::Inbox); });
        names_[NoticesLine]->setText("알림");
        noticeCount_ = place<Words>(*notices, {196, 0, 120, 40}, kLabel, sub, TextAlignment::Right);
        chevron(*notices, 40);

        // What is left lies below the first view, a scroll away
        auto *quiet = named(QuietLine, 48, kBottom, "bell.slash", {});
        names_[QuietLine]->setText("방해 금지");
        quiet_ = makeSwitch(*quiet, kEnd - kSwitchWidth, 48, [this](bool enabled) { setService(Page::Inbox, enabled); });
        lines_[QuietLine].space = [this] { setService(Page::Inbox, !quiet_->isOn()); };
        named(SessionLine, 40, 0, "power", [this] { session(); });
        names_[SessionLine]->setText("잠금 및 종료");

        auto &player = addLine(MediaLine, 56, 20);
        cover_ = place<ImageView>(player, {kEdge - 2, 16, 24, 24});
        cover_->setClipsToBounds(true);
        cover_->layer()->setCornerRadius(6);
        cover_->setContentGravity(ipr::ContentGravity::ResizeAspectFill);
        note_ = place<Mark>(player, {kEdge, 18, kGlyph, kGlyph}, "music.note");
        song_ = place<Words>(player, {kName, 6, 164, 24}, kTitleName);
        artist_ = place<Words>(player, {kName, 30, 164, 20}, kLabel, sub);
        previous_ = Target::round(player, {226, 8, 40, 40}, "backward.end.fill", 17, [this] { if (media()) media()->previous(); });
        play_ = Target::round(player, {266, 8, 40, 40}, "play.fill", 18, [this] { if (media()) media()->playPause(); });
        next_ = Target::round(player, {306, 8, 40, 40}, "forward.end.fill", 17, [this] { if (media()) media()->next(); });
        lines_[MediaLine].space = [this] { if (media()) media()->playPause(); };
    }

    static std::string percent(double value) { return std::to_string(std::lround(value * 100)) + "%"; }

    // Lines the machine has nothing to say on give their room back
    void layoutHome(bool animated) {
        double y = 0;
        const auto arrange = [&] {
            for (auto &line : lines_) {
                line.view->setHidden(!line.shown);
                if (!line.shown) continue;
                y += line.gap;
                line.view->setFrame({0, y, kWidth, line.height});
                y += line.height;
            }
        };
        if (animated) menus::motion::run(.2, true, arrange);
        else View::performWithoutAnimation(arrange);
        scroll_->setContentSize({kWidth, y + kBottom});
    }

    void setShown(LineIndex index, bool shown) {
        if (std::exchange(lines_[index].shown, shown) != shown) layoutHome(visible());
    }

    void updateConnections() {
        const auto network = system() ? system()->network() : os_services::NetworkState{};
        const auto bluetooth = system() ? system()->bluetooth() : os_services::BluetoothState{};
        networkOn_ = network.wifiEnabled;
        const auto show = [this](LineIndex index, const char *kind, const char *symbol, const std::string &name, std::string status, bool available, bool on) {
            auto &view = links_[index];
            view.mark->show(symbol);
            view.title->setText(name.empty() ? kind : menus::oneLine(name));
            const auto &error = errors_[index];
            view.detail->setStyle(kLabel, error.empty() ? sub : danger);
            view.detail->setText(error.empty() ? name.empty() ? std::move(status) : kind + (" " + status) : error);
            view.toggle->setHidden(!available);
            view.toggle->setEnabled(available);
            if (view.toggle->isOn() != on) view.toggle->setOn(on, visible());
        };
        const bool wifi = network.available && network.wifiEnabled;
        show(WifiLine, "Wi-Fi", wifi || !network.available ? "wifi" : "wifi.slash", wifi ? network.ssid : "",
             !network.available ? "사용할 수 없음" : !wifi ? "꺼짐" : network.ssid.empty() ? "연결 안 됨" : "연결됨", network.available, wifi);
        const auto devices = std::ranges::count_if(bluetooth.devices, &os_services::BluetoothDevice::connected);
        const bool blue = bluetooth.available && bluetooth.powered;
        show(BluetoothLine, "블루투스", "bluetooth", blue ? bluetooth.connectedName() : "",
             !bluetooth.available ? "사용할 수 없음" : !blue ? "꺼짐" : devices == 0 ? "연결 안 됨"
             : devices == 1 ? "연결됨" : "외 " + std::to_string(devices - 1) + "대 연결됨", bluetooth.available, blue);
        updateNotices();
    }

    void updateNotices() {
        const auto *service = notifications();
        const size_t count = service ? service->history().size() : 0;
        noticeCount_->setText(count ? std::to_string(count) + "개" : "새 알림 없음");
        if (quiet_->isOn() != (service && service->dnd())) quiet_->setOn(service && service->dnd(), visible());
        setShown(NoticesLine, service);
        setShown(QuietLine, service);
    }

    void setService(Page page, bool enabled) {
        if (page == Page::Wifi && system()) {
            errors_[0].clear();
            system()->setWifiEnabled(enabled);
        } else if (page == Page::Bluetooth && system()) {
            errors_[1].clear();
            system()->setBluetoothEnabled(enabled);
        } else if (page == Page::Inbox && notifications()) {
            notifications()->setDnd(enabled);
        }
    }

    void updateLevels() {
        const auto audio = system() ? system()->audio() : os_services::AudioState{};
        const auto light = system() ? system()->brightness() : os_services::BrightnessState{};
        const auto show = [](LevelLine &view, double value, const std::string &text) {
            if (view.slider->isTracking()) return; // the hand knows better than the last report
            view.value->setFigures(text);
            if (std::abs(view.slider->value() - float(value)) > .0005f) view.slider->setValue(float(value));
        };
        show(levels_[0], light.value, percent(light.value));
        show(levels_[1], std::min(audio.volume, 1.), audio.muted ? "음소거" : percent(audio.volume));
        mute_->mark->show(menus::volumeSymbol(audio.volume, audio.muted));
        const bool lightMode = context_.isLight();
        names_[ThemeLine]->setText(lightMode ? "밝은 화면" : "어두운 화면");
        const size_t selected = lightMode ? 0 : 1;
        if (theme_->selectedSegmentIndex() != selected) theme_->setSelectedSegmentIndex(selected, visible());
        setShown(BrightnessLine, light.available);
        setShown(VolumeLine, audio.available);
        setShown(OutputLine, audio.available);
    }

    void updatePower() {
        const auto battery = system() ? system()->battery() : os_services::BatteryState{};
        const auto profile = system() ? system()->powerProfile() : os_services::PowerProfileState{};
        profiles_ = menus::powerProfiles(profile);
        const auto active = std::ranges::find(profiles_, profile.active, &menus::PowerProfile::id);
        const bool choice = !profiles_.empty();
        marks_[BatteryLine]->show(battery.available ? menus::batterySymbol(battery) : "bolt.fill");
        names_[BatteryLine]->setText(battery.available ? "배터리 " + std::to_string(battery.percent) + "%" : "전원 모드");
        energy_->setText(battery.available ? menus::batteryDetail(battery) : "전원 연결됨");
        profile_->setText(active != profiles_.end() ? active->title : "");
        profileArrow_->setHidden(!choice);
        auto &line = lines_[BatteryLine];
        line.enter = choice ? Run([this] { this->show(Page::Power); }) : Run();
        line.view->run(line.enter);
        setShown(BatteryLine, battery.available || choice);
    }

    void updateMedia() {
        const auto *player = media() ? media()->active() : nullptr;
        if (player) {
            song_->setText(menus::oneLine(player->title.empty() ? player->identity : player->title));
            artist_->setText(menus::oneLine(player->artist.empty() ? player->album : player->artist));
            if (artUrl_ != player->artUrl) {
                artUrl_ = player->artUrl;
                const double scale = surface_->displayScale();
                const bool local = artUrl_.starts_with("file://") || artUrl_.starts_with("/");
                const auto cover = local ? imageOf(icons_.load(artUrl_, int(std::ceil(24 * scale))), scale) : nullptr;
                cover_->setImage(cover);
                note_->setHidden(bool(cover));
            }
            play_->mark->show(player->playing() ? "pause.fill" : "play.fill");
            play_->setEnabled(player->playing() ? player->canPause : player->canPlay);
            previous_->setHidden(!player->canGoPrevious);
            next_->setHidden(!player->canGoNext);
        }
        setShown(MediaLine, player);
    }

    // The name of the output in use. It is read when the panel opens, and at no other time without being asked.
    void readOutputs() {
        if (!lines_[OutputLine].shown) return;
        if (!outputs_) outputs_ = std::make_unique<menus::AudioOutputs>(context_.app.loop());
        outputs_->read([this](std::vector<menus::DetailRow> rows) { nameOutput(rows); });
    }

    void nameOutput(const std::vector<menus::DetailRow> &rows) {
        const auto active = std::ranges::find(rows, true, &menus::DetailRow::active);
        names_[OutputLine]->setText(active == rows.end() ? "소리 출력" : active->title);
        marks_[OutputLine]->show(active == rows.end() ? "speaker.wave.2.fill" : active->symbol);
    }

    // ---- The keyboard ----

    bool keyPressed(const wl::KeyInput &key) {
        if (!key.pressed || !visible()) return false;
        const bool back = (key.modifiers & wl::ModifierShift) != 0;
        switch (key.keysym) {
        case XKB_KEY_Escape:
            if (detail_) this->back();
            else close();
            return true;
        case XKB_KEY_Down: return step(1);
        case XKB_KEY_Up: return step(-1);
        case XKB_KEY_Tab: return step(back ? -1 : 1);
        case XKB_KEY_ISO_Left_Tab: return step(-1);
        case XKB_KEY_Left:
            if (detail_) this->back();
            else adjust(-1);
            return true;
        case XKB_KEY_Right:
            if (!detail_) adjust(1);
            return true;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter: return key.repeats || activate(true);
        case XKB_KEY_space: return key.repeats || activate(false);
        case XKB_KEY_Delete:
            if (const Entry *entry = detail_ && detail_->focus >= 0 ? detail_->at(size_t(detail_->focus)) : nullptr; entry && entry->remove)
                surface_->post(entry->remove);
            return true;
        default: return false;
        }
    }

    // -1 is nowhere, and kLines the button in the bar
    void setFocus(int next) {
        const auto at = [this](int index) -> Target * {
            return index < 0 ? nullptr : index == kLines ? settings_.get() : lines_[size_t(index)].view.get();
        };
        if (auto *before = at(focus_)) before->setFocused(false);
        focus_ = next;
        auto *now = at(next);
        if (!now) return;
        now->setFocused(true);
        if (next == kLines) return;
        const auto center = now->center();
        const auto size = now->bounds().size;
        scroll_->scrollRectToVisible({0, center.y - size.height / 2 - 8, size.width, size.height + 16}, false);
    }

    bool step(int direction) {
        if (detail_) {
            detail_->moveFocus(detail_->focus < 0 ? 0 : detail_->focus + direction);
            return true;
        }
        std::vector<int> order{kLines};
        for (int index = 0; index < kLines; ++index)
            if (lines_[size_t(index)].shown) order.push_back(index);
        const auto here = std::ranges::find(order, focus_);
        const int at = here == order.end() ? (direction > 0 ? 0 : int(order.size())) : int(here - order.begin());
        setFocus(order[size_t(std::clamp(at + direction, 0, int(order.size()) - 1))]);
        return true;
    }

    void adjust(int step) {
        if (focus_ >= 0 && focus_ < kLines && lines_[size_t(focus_)].adjust && system()) lines_[size_t(focus_)].adjust(step);
    }

    bool activate(bool enter) {
        if (detail_) {
            const Entry *entry = detail_->focus >= 0 ? detail_->at(size_t(detail_->focus)) : nullptr;
            if (entry && entry->change) surface_->post([change = entry->change, on = !entry->on] { change(on); });
            else if (entry && entry->choose) surface_->post(entry->choose);
            return true;
        }
        if (focus_ == kLines) settings();
        else if (focus_ >= 0) {
            const auto &line = lines_[size_t(focus_)];
            const Run run = enter && line.enter ? line.enter : line.space ? line.space : line.enter;
            if (run) run();
        }
        return true;
    }

    // ---- The pages ----

    bool on(Page page) const { return detail_ && detail_->page == page; }

    void setBusy(bool busy) {
        detail_->busy = busy;
        if (busy) {
            busyTimer_->start(kSpinnerDelay);
        } else {
            busyTimer_->stop();
            detail_->setBusy(false);
        }
    }

    void showBusy() {
        if (!detail_ || !detail_->busy) return;
        if (detail_->connecting.empty()) detail_->setBusy(true);
        else showRows();
    }

    void endPage() {
        if (!detail_) return;
        ++detail_->request;
        detail_->connecting.clear();
        setBusy(false);
    }

    ViewController::Completion transition() {
        moving_ = true;
        return [this, life = std::weak_ptr(lifetime_)](bool) {
            if (life.expired()) return;
            moving_ = false;
            if (nav_->topViewController() == home_) detail_.reset();
            if (std::exchange(pendingBack_, false) && detail_) back(visible());
        };
    }

    void resetNavigation() {
        if (detail_) back(false);
    }

    void back(bool animated = true) {
        if (!detail_) return;
        endPage();
        if (moving_) {
            pendingBack_ = true;
            return;
        }
        nav_->popToRootViewController(animated, transition());
    }

    void show(Page page) {
        if (moving_ || !visible() || detail_) return;
        static constexpr const char *names[] = {"Wi-Fi", "블루투스", "알림", "소리 출력", "전원 모드"};
        detail_ = make_shared<Detail>(page);
        detail_->controller->view()->setFrame({0, 0, kWidth, kHeight - kBarTop});
        detail_->build(detail_, names[size_t(page)], [this] { back(); });
        const auto item = detail_->controller->navigationItem();
        if (page == Page::Inbox) {
            auto end = barView(76);
            detail_->clear = Target::round(*end, {-2, 2, 88, 36}, {}, 0, [this] { if (notifications()) notifications()->clear(); });
            place<Words>(*detail_->clear, {0, 0, 78, 36}, kStrong, point, TextAlignment::Right)->setText("모두 지우기");
            item->setRightBarButtonItem(barItem(end));
        } else if (page == Page::Wifi || page == Page::Audio) {
            auto end = barView(40);
            detail_->refresh = Target::round(*end, {10, 0, 40, 40}, "arrow.clockwise", 18, [this] { reload(true); });
            detail_->spinner->setFrame({20, 10, 20, 20});
            end->addSubview(detail_->spinner);
            item->setRightBarButtonItem(barItem(end));
        }
        reload(true);
        nav_->pushViewController(detail_->controller, true, transition());
    }

    // The switch the page is about, and below it what can be said when there is no list
    std::vector<Entry> head(const std::string &message = {}) {
        std::vector<Entry> entries;
        const auto add = [&](const char *title, const char *symbol, bool on, Page page) {
            Entry entry;
            entry.kind = Entry::Kind::Toggle;
            entry.id = "#switch";
            entry.title = title;
            entry.symbol = symbol;
            entry.on = on;
            entry.change = [this, page](bool enabled) { setService(page, enabled); };
            entries.push_back(std::move(entry));
        };
        if (on(Page::Wifi) && system() && system()->network().available) add("Wi-Fi 사용", networkOn_ ? "wifi" : "wifi.slash", networkOn_, Page::Wifi);
        if (on(Page::Bluetooth) && system() && system()->bluetooth().available)
            add("블루투스 사용", "bluetooth", system()->bluetooth().powered, Page::Bluetooth);
        if (on(Page::Inbox) && notifications()) add("방해 금지", "bell.slash", notifications()->dnd(), Page::Inbox);
        if (!message.empty()) {
            Entry entry;
            entry.kind = Entry::Kind::Message;
            entry.id = "#message";
            entry.title = message;
            entries.push_back(std::move(entry));
        }
        return entries;
    }

    // Each reply belongs to one visit and one request: closing, switching a radio and asking again retire what is
    // still on its way.
    void reload(bool rescan) {
        if (!detail_ || !visible()) return;
        auto &page = *detail_;
        page.failure.clear();
        page.needsPassword.clear();
        page.connecting.clear();
        const auto request = ++page.request;
        setBusy(false);
        if (on(Page::Inbox)) return showNotices();
        if (on(Page::Power)) return showProfiles();
        if (on(Page::Bluetooth)) {
            page.rows = system() ? menus::bluetoothRows(system()->bluetooth()) : std::vector<menus::DetailRow>{};
            return showRows();
        }
        if (on(Page::Wifi) && (!system() || !networkOn_)) {
            page.rows.clear();
            return showRows();
        }
        setBusy(true);
        showRows();
        auto done = [this, weak = std::weak_ptr(detail_), request](std::vector<menus::DetailRow> rows) {
            const auto page = weak.lock();
            if (!page || page->request != request) return;
            setBusy(false);
            page->rows = std::move(rows);
            if (on(Page::Audio)) nameOutput(page->rows);
            showRows();
        };
        if (on(Page::Audio)) {
            if (!outputs_) outputs_ = std::make_unique<menus::AudioOutputs>(context_.app.loop());
            outputs_->read(std::move(done));
        } else {
            system()->listWifi(rescan, [done = std::move(done)](bool, std::vector<os_services::WifiNetwork> networks) {
                done(menus::wifiRows(std::move(networks)));
            });
        }
    }

    std::string emptyMessage() const {
        const bool wifi = on(Page::Wifi);
        if (on(Page::Audio)) return detail_->busy ? "소리 출력을 확인하고 있어요." : "쓸 수 있는 소리 출력이 없어요.";
        const bool available = system() && (wifi ? system()->network().available : system()->bluetooth().available);
        if (!available) return wifi ? "이 기기에서 Wi-Fi를 사용할 수 없어요." : "이 기기에서 블루투스를 사용할 수 없어요.";
        if (!(wifi ? networkOn_ : system()->bluetooth().powered)) return wifi ? "켜면 주변 네트워크가 보여요." : "켜면 등록된 기기가 보여요.";
        return !wifi ? "등록된 기기가 없어요." : detail_->busy ? "네트워크를 찾고 있어요." : "주변에 네트워크가 없어요.";
    }

    void showRows() {
        auto &page = *detail_;
        auto entries = head(page.rows.empty() ? emptyMessage() : "");
        for (const auto &row : page.rows) {
            Entry entry;
            entry.id = row.id;
            entry.title = menus::oneLine(row.title);
            entry.symbol = row.symbol;
            entry.active = row.active;
            if (on(Page::Wifi)) {
                entry.detail = std::string(row.active ? "연결됨 · " : "") + (row.locked ? "보안 네트워크" : "개방형 네트워크");
                if (!row.active) entry.value = row.status;
            } else if (on(Page::Bluetooth)) {
                entry.detail = !row.active ? "연결 안 됨" : row.status == "연결됨" ? row.status : "연결됨 · " + row.status;
            } else if (row.active) {
                entry.detail = "사용 중";
            }
            if (row.id == page.connecting) {
                entry.busy = true;
                entry.detail = on(Page::Audio) ? "바꾸는 중" : row.active ? "연결을 끊는 중" : "연결하는 중";
            } else if (row.id == page.failure) {
                entry.failed = true;
                entry.detail = page.needsPassword == row.id ? "암호가 필요해요. 한 번 더 누르면 설정에서 연결할 수 있어요."
                               : on(Page::Audio)            ? "출력을 바꾸지 못했어요. 한 번 더 눌러 주세요."
                                                            : "연결하지 못했어요. 한 번 더 눌러 주세요.";
            }
            entry.choose = [this, row] { choose(row); };
            entries.push_back(std::move(entry));
        }
        page.show(std::move(entries));
    }

    void showProfiles() {
        std::vector<Entry> entries;
        const auto active = system() ? system()->powerProfile().active : std::string();
        for (const auto &profile : profiles_) {
            Entry entry;
            entry.id = profile.id;
            entry.title = profile.title;
            entry.active = profile.id == active;
            if (entry.active) entry.detail = "사용 중";
            entry.choose = [this, id = profile.id] { if (system()) system()->setPowerProfile(id); };
            entries.push_back(std::move(entry));
        }
        detail_->show(std::move(entries));
    }

    void choose(const menus::DetailRow &row) {
        if (!detail_ || moving_ || detail_->busy || !system()) return;
        if (on(Page::Wifi) && detail_->needsPassword == row.id) return settings();
        if (!on(Page::Bluetooth) && row.active) return;
        detail_->failure.clear();
        detail_->needsPassword.clear();
        detail_->connecting = row.id;
        setBusy(true);
        auto done = [this, weak = std::weak_ptr(detail_), request = ++detail_->request, id = row.id](bool ok) {
            const auto page = weak.lock();
            if (!page || page->request != request) return;
            page->connecting.clear();
            setBusy(false);
            if (ok) return reload(false);
            page->failure = id;
            showRows();
        };
        if (on(Page::Audio)) {
            outputs_->select(row.id, std::move(done));
        } else if (on(Page::Bluetooth)) {
            system()->connectBluetooth(row.id, !row.active, std::move(done));
        } else {
            system()->connectWifi(row.id, [weak = std::weak_ptr(detail_), request = detail_->request, row,
                                           done = std::move(done)](bool ok, const std::string &reason) {
                if (const auto page = weak.lock(); page && page->request == request && !ok &&
                    (row.locked || reason.find("Secrets") != std::string::npos)) page->needsPassword = row.id;
                done(ok);
            });
        }
    }

    void showNotices() {
        auto *service = notifications();
        const bool none = !service || service->history().empty();
        auto entries = head(none ? "새 알림이 없어요." : "");
        if (service) {
            const auto now = menus::wallClockMs();
            const double scale = surface_->displayScale();
            for (const auto &note : service->history()) {
                Entry entry;
                entry.kind = Entry::Kind::Notice;
                entry.id = std::to_string(note.id);
                entry.title = menus::oneLine(note.summary.empty() ? note.appName : note.summary);
                entry.detail = std::string(menus::trimmed(note.body));
                entry.value = (note.summary.empty() || note.appName.empty() ? "" : menus::oneLine(note.appName) + " · ") + menus::ago(note.receivedMs, now);
                entry.symbol = "bell";
                entry.picture = imageOf(os_services::NotificationService::icon(note, int(std::ceil(24 * scale)), icons_), scale);
                // Not from inside the line that goes away with it
                entry.remove = [this, service, id = note.id] { surface_->post([service, id] { service->remove(id); }); };
                if (!note.closed && note.hasDefaultAction) {
                    entry.choose = [this, service, id = note.id] {
                        close();
                        service->invokeAction(id);
                    };
                }
                entries.push_back(std::move(entry));
            }
        }
        detail_->clear->setHidden(none);
        detail_->show(std::move(entries));
    }

    ShellContext &context_;
    std::optional<bool> appearance_;
    shared_ptr<int> lifetime_ = make_shared<int>();
    // Made when the panel first opens, not before
    std::unique_ptr<menus::PanelSurface> surface_;
    std::unique_ptr<menus::AudioOutputs> outputs_;
    std::unique_ptr<wl::Timer> busyTimer_, goneTimer_;
    menus::Connections connections_;
    os_services::IconResolver icons_;

    shared_ptr<VisualEffectView> glass_;
    shared_ptr<View> body_;
    shared_ptr<NavigationController> nav_;
    shared_ptr<ViewController> home_;
    shared_ptr<Detail> detail_;
    shared_ptr<ScrollView> scroll_;
    std::array<Line, kLines> lines_;
    std::array<ConnectionLine, 2> links_;
    std::array<LevelLine, 2> levels_;
    std::array<shared_ptr<Mark>, kLines> marks_;
    std::array<shared_ptr<Words>, kLines> names_;
    std::array<std::string, 2> errors_;
    shared_ptr<Target> settings_, mute_, previous_, play_, next_;
    shared_ptr<SegmentedControl> theme_;
    shared_ptr<Switch> quiet_;
    shared_ptr<Words> energy_, profile_, noticeCount_, song_, artist_;
    shared_ptr<Mark> profileArrow_, note_;
    shared_ptr<ImageView> cover_;
    std::vector<menus::PowerProfile> profiles_;
    std::string artUrl_;
    int focus_ = -1;
    unsigned turn_ = 0;
    bool leaving_ = false, moving_ = false, pendingBack_ = false, networkOn_ = false;
};

ControlCenterPanel::ControlCenterPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
ControlCenterPanel::~ControlCenterPanel() = default;

void ControlCenterPanel::open() { if (impl_) impl_->open(); }
void ControlCenterPanel::close() { if (impl_) impl_->close(); }
void ControlCenterPanel::toggle() { setVisible(!isVisible()); }
void ControlCenterPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->appearance_ = lightMode;
    if (impl_->surface_) impl_->surface_->setAppearance(lightMode);
}
void ControlCenterPanel::setVisible(bool visible) { if (visible) open(); else close(); }
bool ControlCenterPanel::isVisible() const { return impl_ && impl_->visible(); }
void ControlCenterPanel::shutdown() { impl_.reset(); }
uiui::LinuxHost *ControlCenterPanel::host() const { return impl_ && impl_->surface_ ? &impl_->surface_->host() : nullptr; }

} // namespace os_shell
