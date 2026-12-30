#include "Widgets.h"
#include "os_shell/shell_context.hpp"
#include <algorithm>
#include <cmath>

using namespace uiui;
using os_shell::ShellPalette;

// ---- Colors ----

namespace theme {
namespace {
template <typename F> Color byAppearance(F pick) {
    return Color::dynamic([pick](const TraitCollection &traits) {
        return pick(traits.userInterfaceStyle != UserInterfaceStyle::Dark);
    });
}
} // namespace

// Views compare dynamic colors by their provider, so each exists once.
#define THEME_COLOR(NAME, EXPRESSION)                                             \
    const Color &NAME() {                                                         \
        static const Color color = byAppearance([](bool light) -> Color { return EXPRESSION; }); \
        return color;                                                             \
    }
THEME_COLOR(window, light ? Color::withWhite(0.953f) : Color::withWhite(0.110f))
THEME_COLOR(sidebar, light ? Color::withWhite(0.985f) : Color::withWhite(0.153f))
THEME_COLOR(card, light ? Color::withWhite(1) : Color::withWhite(0.165f))
THEME_COLOR(hairline, ShellPalette::hairline(light))
THEME_COLOR(fill, ShellPalette::surfaceSubtle(light))
THEME_COLOR(fillHover, ShellPalette::surfaceHover(light))
THEME_COLOR(ink, ShellPalette::inkPrimary(light))
THEME_COLOR(inkSecondary, ShellPalette::inkSecondary(light))
THEME_COLOR(inkMuted, ShellPalette::inkMuted(light))
THEME_COLOR(accent, ShellPalette::accent(light))
THEME_COLOR(green, ShellPalette::green(light))
THEME_COLOR(amber, ShellPalette::amber(light))
THEME_COLOR(red, ShellPalette::red(light))
#undef THEME_COLOR
} // namespace theme

std::shared_ptr<const Image> symbol(const char *name, double size, ImageSymbolWeight weight) {
    return Image::systemNamed(name, ImageSymbolConfiguration::withPointSize(size, weight));
}

std::shared_ptr<Label> makeLabel(const std::string &text, double size, FontWeight weight, const Color &color) {
    auto label = std::make_shared<Label>();
    label->setText(text);
    label->setFont(Font::systemFont(size, weight));
    label->setTextColor(color);
    label->setUserInteractionEnabled(false);
    return label;
}

namespace {
constexpr double kPadding = 16;
constexpr double kGap = 16; // between text and control
constexpr double kRowHeight = 46;
double pixelScale = 1;

void round(View &view, double radius) {
    view.layer()->setCornerRadius(radius);
    view.layer()->setCornerCurve(ipr::CornerCurve::Continuous);
}

double textHeight(const Label &label, double width) {
    return label.text().empty() ? 0 : std::ceil(label.sizeThatFits({width, 10000}).height);
}

double textWidth(const Label &label) {
    return label.text().empty() ? 0 : std::ceil(label.intrinsicContentSize().width) + 1;
}
} // namespace

void setPixelScale(double scale) {
    pixelScale = scale > 0 ? scale : 1;
}

double snapped(double value) {
    return std::round(value * pixelScale) / pixelScale;
}

ipr::Rect snapped(ipr::Rect frame) {
    return {snapped(frame.origin.x), snapped(frame.origin.y), std::ceil(frame.size.width * pixelScale - 0.01) / pixelScale,
            std::ceil(frame.size.height * pixelScale - 0.01) / pixelScale};
}

double hairlineWidth() {
    return 1 / pixelScale;
}

// ---- Hover ----

std::shared_ptr<HoverTracker> HoverTracker::attach(View &view, std::function<void(bool)> changed) {
    auto tracker = std::make_shared<HoverTracker>();
    tracker->changed_ = std::move(changed);
    auto recognizer = std::make_shared<HoverGestureRecognizer>();
    recognizer->addTarget(tracker, &HoverTracker::handle);
    view.addGestureRecognizer(recognizer);
    return tracker;
}

void HoverTracker::handle(HoverGestureRecognizer &recognizer) {
    switch (recognizer.state()) {
        case GestureState::Began: changed_(true); break;
        case GestureState::Ended:
        case GestureState::Cancelled:
        case GestureState::Failed: changed_(false); break;
        default: break;
    }
}

// ---- PillButton ----

std::shared_ptr<PillButton>
PillButton::create(const std::string &title, std::function<void()> action, Style style, const char *symbolName) {
    auto button = std::make_shared<PillButton>();
    button->setTitleFontSize(13);
    button->setTitleFontWeight(FontWeight::Semibold);
    if (symbolName) {
        const auto image = symbol(symbolName, 12, ImageSymbolWeight::Semibold);
        button->setImage(image);
        button->symbolWidth_ = image ? image->size().width + 5 : 0;
        button->setImageEdgeInsets({0, 0, 0, 5});
        button->setTitleEdgeInsets({0, 5, 0, 0});
    }
    round(*button, 15);
    button->setText(title);
    button->addAction([action = std::move(action)](const std::shared_ptr<Control> &) { action(); }, ControlEvent::TouchUpInside);
    button->hover_ = HoverTracker::attach(*button, [weak = button.get()](bool over) {
        weak->hovered_ = over;
        weak->updateColors();
    });
    button->setStyle(style);
    return button;
}

void PillButton::setText(const std::string &title) {
    if (title != title_) {
        title_ = title;
        setTitle(title);
    }
}

void PillButton::setStyle(Style style) {
    style_ = style;
    const auto color = style == Style::Prominent ? Color::white() : style == Style::Destructive ? theme::red() : theme::ink();
    setTitleColor(color);
    setTintColor(color);
    updateColors();
}

ipr::Size PillButton::fittedSize() const {
    static const auto measure = makeLabel("", 13, FontWeight::Semibold, theme::ink());
    measure->setText(title_);
    return {::textWidth(*measure) + symbolWidth_ + 28, 30};
}

void PillButton::stateDidChange() {
    Button::stateDidChange();
    updateColors();
}

void PillButton::updateColors() {
    const bool raised = hovered_ && isEnabled();
    if (style_ == Style::Prominent) {
        setBackgroundColor(theme::accent());
    } else {
        setBackgroundColor(raised || isHighlighted() ? theme::fillHover() : theme::fill());
    }
    setAlpha(!isEnabled() ? 0.4 : isHighlighted() ? 0.7 : 1);
}

// ---- Badge ----

std::shared_ptr<Badge> Badge::create() {
    auto badge = std::make_shared<Badge>();
    badge->setUserInteractionEnabled(false);
    badge->setBackgroundColor(theme::fill());
    round(*badge, 13);
    badge->dot_ = std::make_shared<View>();
    round(*badge->dot_, 3.5);
    badge->label_ = makeLabel("", 12.5, FontWeight::Medium, theme::ink());
    badge->addSubview(badge->dot_);
    badge->addSubview(badge->label_);
    return badge;
}

void Badge::set(const std::string &text, Tone tone) {
    if (initialized_ && label_->text() == text && tone_ == tone) return;
    initialized_ = true;
    tone_ = tone;
    label_->setText(text);
    dot_->setBackgroundColor(tone == Tone::Good ? theme::green() : tone == Tone::Bad ? theme::red() : theme::inkMuted());
    setNeedsLayout();
}

ipr::Size Badge::fittedSize() const {
    return {::textWidth(*label_) + 35, 26};
}

void Badge::layoutSubviews() {
    const auto size = bounds().size;
    dot_->setFrame(snapped(ipr::Rect{11, (size.height - 7) / 2, 7, 7}));
    label_->setFrame(snapped(ipr::Rect{24, 0, size.width - 24, size.height}));
}

// ---- SettingRow ----

std::shared_ptr<SettingRow> SettingRow::create(const std::string &title, const std::string &hint) {
    auto row = std::make_shared<SettingRow>();
    row->title_ = makeLabel(title, 14, FontWeight::Medium, theme::ink());
    row->hint_ = makeLabel(hint, 12, FontWeight::Regular, theme::inkMuted());
    row->hint_->setNumberOfLines(0);
    row->hint_->setLineBreakMode(LineBreakMode::WordWrapping);
    row->addSubview(row->title_);
    row->addSubview(row->hint_);
    return row;
}

void SettingRow::setHint(const std::string &hint) {
    if (hint_->text() == hint) return;
    hint_->setText(hint);
    setNeedsLayout();
}

void SettingRow::setIcon(const char *symbolName, const Color &color) {
    if (!icon_) {
        icon_ = std::make_shared<ImageView>();
        icon_->setUserInteractionEnabled(false);
        addSubview(icon_);
    }
    if (iconSymbol_ != symbolName) {
        iconSymbol_ = symbolName;
        icon_->setImage(symbol(symbolName, 15));
    }
    icon_->setTintColor(color);
}

void SettingRow::setTrailing(std::shared_ptr<View> view, ipr::Size size) {
    setTrailing(std::move(view), [size] { return size; });
}

void SettingRow::setTrailing(std::shared_ptr<View> view, std::function<ipr::Size()> fits) {
    trailing_ = std::move(view);
    fits_ = std::move(fits);
    addSubview(trailing_);
}

void SettingRow::setRowEnabled(bool enabled) {
    if (rowEnabled_ == enabled) return;
    rowEnabled_ = enabled;
    title_->setAlpha(enabled ? 1 : 0.45);
    hint_->setAlpha(enabled ? 1 : 0.45);
    if (const auto control = std::dynamic_pointer_cast<Control>(trailing_)) control->setEnabled(enabled);
}

std::shared_ptr<Switch> SettingRow::addSwitch(std::function<void(bool)> action) {
    auto toggle = std::make_shared<Switch>();
    toggle->addAction([action = std::move(action)](const std::shared_ptr<Control> &sender) {
        action(std::static_pointer_cast<Switch>(sender)->isOn());
    }, ControlEvent::ValueChanged);
    setTrailing(toggle, {63, 28});
    return toggle;
}

namespace {

void redrawTitles(View &view) {
    for (const auto &child : view.allSubviews()) {
        if (const auto label = std::dynamic_pointer_cast<Label>(child)) {
            label->setNeedsDisplay();
            label->layoutIfNeeded();
        } else {
            redrawTitles(*child);
        }
    }
}

} // namespace

void showTitlesAtOnce(SegmentedControl &control) {
    View::animate(0, 0, {}, [&control] { redrawTitles(control); });
}

std::shared_ptr<SegmentedControl>
SettingRow::addSegments(std::vector<std::string> titles, double width, std::function<void(size_t)> action) {
    auto control = std::make_shared<SegmentedControl>();
    std::vector<Segment> segments;
    for (auto &title : titles) segments.push_back({std::move(title), nullptr});
    control->setSegments(std::move(segments));
    control->addAction([action = std::move(action)](const std::shared_ptr<Control> &sender) {
        const auto control = std::static_pointer_cast<SegmentedControl>(sender);
        showTitlesAtOnce(*control);
        if (const auto index = control->selectedSegmentIndex()) action(*index);
    }, ControlEvent::ValueChanged);
    setTrailing(control, {width, 32});
    return control;
}

std::shared_ptr<Label> SettingRow::addValue() {
    value_ = makeLabel("", 14, FontWeight::Regular, theme::inkMuted());
    value_->setTextAlignment(TextAlignment::Right);
    setTrailing(value_, [label = value_.get()] { return ipr::Size{::textWidth(*label), 20}; });
    return value_;
}

std::shared_ptr<PillButton> SettingRow::addButton(std::shared_ptr<PillButton> button) {
    setTrailing(button, [raw = button.get()] { return raw->fittedSize(); });
    return button;
}

ipr::Size SettingRow::trailingSize(double width) const {
    auto size = fits_ ? fits_() : ipr::Size{};
    // A long value gives way to the title; controls keep their size
    if (value_) size.width = std::min(size.width, width - textLeft() - kPadding - kGap - ::textWidth(*title_));
    return size;
}

double SettingRow::textWidth(double width, double trailing) const {
    return std::max(0.0, width - textLeft() - kPadding - (trailing > 0 ? trailing + kGap : 0));
}

double SettingRow::heightFor(double width) const {
    const double hint = textHeight(*hint_, textWidth(width, trailingSize(width).width));
    return std::max(hint > 0 ? 58.0 : kRowHeight, 18 + (hint > 0 ? 3 + hint : 0) + 24);
}

void SettingRow::layoutSubviews() {
    const auto size = bounds().size;
    const auto trailing = trailingSize(size.width);
    const double width = textWidth(size.width, trailing.width);
    const double hint = textHeight(*hint_, width);
    const double left = textLeft();
    double y = std::round((size.height - 18 - (hint > 0 ? 3 + hint : 0)) / 2);
    title_->setFrame(snapped(ipr::Rect{left, y, width, 18}));
    hint_->setFrame(snapped(ipr::Rect{left, y + 21, width, hint}));
    if (icon_) {
        const auto icon = icon_->sizeThatFits({});
        icon_->setFrame(snapped(ipr::Rect{23 + kPadding / 2 - icon.width / 2 - 2, (size.height - icon.height) / 2, icon.width, icon.height}));
    }
    if (trailing_) {
        trailing_->setFrame(snapped(ipr::Rect{size.width - kPadding - trailing.width, (size.height - trailing.height) / 2, trailing.width, trailing.height}));
    }
}

std::vector<Row::Target> SettingRow::targets() const {
    if (!trailing_ || value_ || !trailing_->isUserInteractionEnabled()) return {};
    if (const auto segments = std::dynamic_pointer_cast<SegmentedControl>(trailing_)) {
        std::vector<Target> result;
        const auto titles = segments->segments();
        const auto frames = segments->segmentFrames();
        const auto origin = segments->center();
        const auto size = segments->bounds().size;
        for (size_t index = 0; index < std::min(titles.size(), frames.size()); ++index) {
            const auto &f = frames[index];
            result.push_back({title_->text() + "/" + titles[index].title,
                              {origin.x - size.width / 2 + f.origin.x + f.size.width / 2, origin.y}});
        }
        return result;
    }
    return {{title_->text(), trailing_->center()}};
}

// ---- SliderRow ----

namespace {

// UiUi's slider only answers to its thumb, as on a phone. With a pointer, a press on the track brings the
// thumb there and goes on as a drag: the value moves before the slider looks at where the press was.
void answerOnTrack(const std::shared_ptr<Slider> &slider) {
    for (const auto &recognizer : slider->gestureRecognizers()) {
        if (!recognizer->isGestureType(GestureType::LongPress)) continue;
        recognizer->setShouldBegin([slider = slider.get(), press = recognizer.get()] {
            const auto at = press->locationInView(slider->shared_from_this());
            const auto track = slider->trackRectForBounds(slider->bounds());
            if (!at || !slider->isEnabled() || slider->isTracking() || track.size.width <= 0) return true;
            const auto thumb = slider->thumbRectForBounds(slider->bounds(), track, slider->value());
            if (at->x >= thumb.origin.x && at->x <= thumb.origin.x + thumb.size.width) return true;
            if (at->x < track.origin.x - 4 || at->x > track.origin.x + track.size.width + 4) return true;
            const double part = std::clamp((at->x - track.origin.x) / track.size.width, 0.0, 1.0);
            slider->setValue(slider->minimumValue() + float(part) * (slider->maximumValue() - slider->minimumValue()));
            slider->layoutIfNeeded();
            slider->sendActionsForControlEvents(ControlEvent::ValueChanged);
            return true;
        });
    }
}

} // namespace

std::shared_ptr<SliderRow>
SliderRow::create(const std::string &title, const char *lowSymbol, const char *highSymbol, float minimum, float maximum) {
    auto row = std::make_shared<SliderRow>();
    row->title_ = makeLabel(title, 14, FontWeight::Medium, theme::ink());
    row->value_ = makeLabel("", 13, FontWeight::Semibold, theme::inkMuted());
    row->value_->setTextAlignment(TextAlignment::Right);
    row->slider_ = std::make_shared<Slider>();
    row->slider_->setMinimumValue(minimum);
    row->slider_->setMaximumValue(maximum);
    if (lowSymbol) row->slider_->setMinimumValueImage(symbol(lowSymbol, 15));
    if (highSymbol) row->slider_->setMaximumValueImage(symbol(highSymbol, 15));
    row->slider_->setTintColor(theme::inkMuted()); // the symbols
    row->slider_->setMinimumTrackTintColor(theme::accent());
    row->slider_->addAction([raw = row.get()](const std::shared_ptr<Control> &sender) {
        const float value = std::static_pointer_cast<Slider>(sender)->value();
        raw->showValue(value);
        if (raw->onChange) raw->onChange(value);
    }, ControlEvent::ValueChanged);
    answerOnTrack(row->slider_);
    row->addSubview(row->title_);
    row->addSubview(row->value_);
    row->addSubview(row->slider_);
    return row;
}

void SliderRow::setValue(float value) {
    if (slider_->isTracking()) return;
    if (std::abs(slider_->value() - value) > 0.001f) slider_->setValue(value);
    showValue(value);
}

void SliderRow::showValue(float value) {
    const std::string text = format ? format(value) : std::to_string(std::lround(value * 100)) + "%";
    if (value_->text() != text) value_->setText(text);
}

void SliderRow::setRowEnabled(bool enabled) {
    title_->setAlpha(enabled ? 1 : 0.45);
    value_->setAlpha(enabled ? 1 : 0.45);
    slider_->setEnabled(enabled);
}

void SliderRow::layoutSubviews() {
    const double width = bounds().size.width - 2 * kPadding;
    title_->setFrame(snapped(ipr::Rect{kPadding, 13, width - 80, 18}));
    value_->setFrame(snapped(ipr::Rect{kPadding + width - 80, 13, 80, 18}));
    slider_->setFrame(snapped(ipr::Rect{kPadding, 35, width, 36}));
}

std::vector<Row::Target> SliderRow::targets() const {
    const auto frame = slider_->trackRectForBounds(slider_->bounds());
    const double left = kPadding + frame.origin.x;
    // Without symbols the track ends where the slider does, and that edge is no longer part of it
    const double right = kPadding + std::min(frame.origin.x + frame.size.width, slider_->bounds().size.width - 1);
    return {{title_->text() + "/0%", {left, 53}}, {title_->text() + "/100%", {right, 53}}};
}

// ---- TextRow ----

std::shared_ptr<TextRow> TextRow::create(const std::string &text) {
    auto row = std::make_shared<TextRow>();
    row->label_ = makeLabel(text, 13, FontWeight::Regular, theme::inkMuted());
    row->label_->setNumberOfLines(0);
    row->label_->setLineBreakMode(LineBreakMode::WordWrapping);
    row->addSubview(row->label_);
    return row;
}

double TextRow::heightFor(double width) const {
    return textHeight(*label_, width - 2 * kPadding) + 26;
}

void TextRow::layoutSubviews() {
    const auto size = bounds().size;
    label_->setFrame(snapped(ipr::Rect{kPadding, 13, size.width - 2 * kPadding, std::max(0.0, size.height - 26)}));
}

// ---- ActionRow ----

class ActionRow::Surface final : public Control {
    public:
    void start(std::function<void()> action) {
        addAction([action = std::move(action)](const std::shared_ptr<Control> &) { action(); }, ControlEvent::TouchUpInside);
        hover_ = HoverTracker::attach(*this, [this](bool over) {
            hovered_ = over;
            stateDidChange();
        });
    }

    protected:
    void stateDidChange() override {
        Control::stateDidChange();
        setBackgroundColor(isHighlighted() ? theme::fillHover() : hovered_ ? theme::fill() : Color::clear());
    }

    private:
    bool hovered_ = false;
    std::shared_ptr<HoverTracker> hover_;
};

std::shared_ptr<ActionRow> ActionRow::create(
    const char *symbolName, const Color &symbolColor, const std::string &title, const std::string &detail,
    std::function<void()> action
) {
    auto row = std::make_shared<ActionRow>();
    row->surface_ = std::make_shared<Surface>();
    row->surface_->start(std::move(action));
    row->icon_ = std::make_shared<ImageView>(symbol(symbolName, 15));
    row->icon_->setTintColor(symbolColor);
    row->icon_->setUserInteractionEnabled(false);
    row->title_ = makeLabel(title, 14, FontWeight::Medium, theme::ink());
    row->detail_ = makeLabel(detail, 13, FontWeight::Regular, theme::inkMuted());
    row->detail_->setTextAlignment(TextAlignment::Right);
    row->addSubview(row->surface_);
    row->addSubview(row->icon_);
    row->addSubview(row->title_);
    row->addSubview(row->detail_);
    return row;
}

void ActionRow::layoutSubviews() {
    const auto size = bounds().size;
    surface_->setFrame(bounds());
    const auto icon = icon_->sizeThatFits({});
    icon_->setFrame(snapped(ipr::Rect{29 - icon.width / 2, (size.height - icon.height) / 2, icon.width, icon.height}));
    const double detail = std::min(::textWidth(*detail_), size.width / 2);
    title_->setFrame(snapped(ipr::Rect{46, 0, size.width - 46 - kPadding - detail - 12, size.height}));
    detail_->setFrame(snapped(ipr::Rect{size.width - kPadding - detail, 0, detail, size.height}));
}

std::vector<Row::Target> ActionRow::targets() const {
    return {{title_->text(), surface_->center()}};
}

// ---- LogRow ----

std::shared_ptr<LogRow>
LogRow::create(const std::string &time, const std::string &action, const std::string &detail, std::optional<bool> ok) {
    auto row = std::make_shared<LogRow>();
    row->setUserInteractionEnabled(false);
    row->time_ = makeLabel(time, 12, FontWeight::Regular, theme::inkMuted());
    row->action_ = makeLabel(action, 13, FontWeight::Medium, theme::ink());
    row->detail_ = makeLabel(detail, 12, FontWeight::Regular, theme::inkMuted());
    const bool failed = ok == false;
    row->result_ = makeLabel(!ok ? "" : failed ? "실패" : "완료", 12, failed ? FontWeight::Semibold : FontWeight::Regular,
                             failed ? theme::red() : theme::inkMuted());
    row->result_->setTextAlignment(TextAlignment::Right);
    for (const auto &label : {row->time_, row->action_, row->detail_, row->result_}) row->addSubview(label);
    return row;
}

void LogRow::layoutSubviews() {
    const auto size = bounds().size;
    const double action = std::min(::textWidth(*action_), 190.0);
    const double right = size.width - kPadding - 36;
    time_->setFrame(snapped(ipr::Rect{kPadding, 0, 60, size.height}));
    action_->setFrame(snapped(ipr::Rect{kPadding + 64, 0, action, size.height}));
    detail_->setFrame(snapped(ipr::Rect{kPadding + 74 + action, 0, std::max(0.0, right - 84 - action), size.height}));
    result_->setFrame(snapped(ipr::Rect{right, 0, 36, size.height}));
}

// ---- ButtonsRow ----

std::shared_ptr<ButtonsRow> ButtonsRow::create(std::vector<std::shared_ptr<PillButton>> buttons) {
    auto row = std::make_shared<ButtonsRow>();
    row->buttons_ = std::move(buttons);
    for (const auto &button : row->buttons_) row->addSubview(button);
    return row;
}

double ButtonsRow::arrange(double width, bool places) const {
    double x = kPadding, y = 12;
    for (const auto &button : buttons_) {
        const auto size = button->fittedSize();
        if (x > kPadding && x + size.width > width - kPadding) {
            x = kPadding;
            y += size.height + 8;
        }
        if (places) button->setFrame(snapped(ipr::Rect{x, y, size.width, size.height}));
        x += size.width + 8;
    }
    return y + 30 + 12;
}

std::vector<Row::Target> ButtonsRow::targets() const {
    std::vector<Target> result;
    for (const auto &button : buttons_) result.push_back({button->currentTitle().value_or(""), button->center()});
    return result;
}

// ---- Card ----

std::shared_ptr<Card> Card::create() {
    auto card = std::make_shared<Card>();
    card->setBackgroundColor(theme::card());
    card->setClipsToBounds(true);
    round(*card, 16);
    return card;
}

void Card::insert(const std::shared_ptr<Row> &row) {
    rows_.push_back(row);
    addSubview(row);
    lines_.push_back(std::make_shared<View>());
    lines_.back()->setUserInteractionEnabled(false);
    lines_.back()->setBackgroundColor(theme::hairline());
    addSubview(lines_.back());
    setNeedsLayout();
}

void Card::replaceRows(size_t keep, std::vector<std::shared_ptr<Row>> rows) {
    for (size_t index = keep; index < rows_.size(); ++index) {
        rows_[index]->removeFromSuperview();
        lines_[index]->removeFromSuperview();
    }
    rows_.resize(std::min(keep, rows_.size()));
    lines_.resize(rows_.size());
    for (const auto &row : rows) insert(row);
}

void Card::setRowHidden(const std::shared_ptr<Row> &row, bool hidden) {
    if (row->isHidden() != hidden) {
        row->setHidden(hidden);
        setNeedsLayout();
    }
}

double Card::heightFor(double width) const {
    double height = 0;
    for (const auto &row : rows_) height += row->isHidden() ? 0 : snapped(row->heightFor(width));
    return height;
}

void Card::layoutSubviews() {
    const double width = bounds().size.width;
    double y = 0;
    for (size_t index = 0; index < rows_.size(); ++index) {
        auto &row = *rows_[index];
        auto &line = *lines_[index];
        // Its line lies above it, where the one before it starts its text
        line.setHidden(row.isHidden() || y == 0);
        if (row.isHidden()) continue;
        const double inset = row.separatorInset();
        line.setFrame(snapped(ipr::Rect{inset, y, width - inset, hairlineWidth()}));
        const double height = snapped(row.heightFor(width));
        row.setFrame(snapped(ipr::Rect{0, y, width, height}));
        y += height;
    }
}

// ---- Page ----

std::shared_ptr<Page> Page::create() {
    return std::make_shared<Page>();
}

std::shared_ptr<Card> Page::addCard(const std::string &heading, const std::string &note) {
    Group group{makeLabel(heading, 13, FontWeight::Semibold, theme::inkMuted()), Card::create(),
                makeLabel(note, 12, FontWeight::Regular, theme::inkMuted())};
    group.note->setNumberOfLines(0);
    group.note->setLineBreakMode(LineBreakMode::WordWrapping);
    addSubview(group.heading);
    addSubview(group.card);
    addSubview(group.note);
    groups_.push_back(group);
    return group.card;
}

void Page::bind(std::function<void()> update) {
    update();
    updates_.push_back(std::move(update));
}

void Page::refresh() {
    for (const auto &update : updates_) update();
    setNeedsLayout();
}

double Page::arrange(double width, bool places) const {
    double y = 4;
    for (const auto &group : groups_) {
        const bool visible = std::ranges::any_of(group.card->rows(), [](const auto &row) { return !row->isHidden(); });
        if (places) group.card->setHidden(!visible);
        if (!visible && group.note->text().empty() && !group.card->rows().empty()) {
            if (places) group.heading->setFrame({});
            continue;
        }
        if (!group.heading->text().empty()) {
            if (places) group.heading->setFrame(snapped(ipr::Rect{kPadding, y, width - 2 * kPadding, 18}));
            y += 25;
        }
        const double height = group.card->heightFor(width);
        if (places) {
            group.card->setFrame(snapped(ipr::Rect{0, y, width, height}));
            group.card->setNeedsLayout();
            for (const auto &row : group.card->rows()) row->setNeedsLayout();
        }
        y += height;
        const double note = textHeight(*group.note, width - 2 * kPadding);
        if (places) group.note->setFrame(snapped(ipr::Rect{kPadding, y + 8, width - 2 * kPadding, note}));
        y += (note > 0 ? note + 8 : 0) + 22;
    }
    return y + 2;
}

double Page::heightFor(double width) const {
    return arrange(width, false);
}

void Page::layoutSubviews() {
    arrange(bounds().size.width, true);
}

std::vector<Row::Target> Page::targets(const std::shared_ptr<View> &root) const {
    std::vector<Row::Target> result;
    for (const auto &group : groups_) {
        for (const auto &row : group.card->rows()) {
            if (row->isHidden()) continue;
            for (auto target : row->targets()) {
                if (const auto point = row->convertPointToView(target.point, root)) result.push_back({target.name, *point});
            }
        }
    }
    return result;
}
