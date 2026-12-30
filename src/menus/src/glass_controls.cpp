#include "glass_controls.hpp"

#include "UiUi/Events/Touch.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace os_shell::menus {

using namespace uiui;

namespace {
void raise(View &view, float opacity, double radius, double y) {
    view.layer()->setShadowPathIsBounds(true);
    view.layer()->setShadowColor(ipr::Color{0.02f, 0.03f, 0.07f, 1});
    view.layer()->setShadowOpacity(opacity);
    view.layer()->setShadowRadius(radius);
    view.layer()->setShadowOffset({0, y});
}
} // namespace

// ---- Cards ----

void place(View &view, const wayland::Rect &rect) {
    view.setBounds({0, 0, rect.width, rect.height});
    view.setCenter({rect.x + rect.width / 2, rect.y + rect.height / 2});
}

Sheet makeSheet(View &root, const wayland::Rect &rect, double radius) {
    Sheet sheet{add(root, makeGlass(radius), toFrame(rect)), std::make_shared<View>()};
    // The veil goes with the body, which is never larger than the glass
    sheet.body->setBackgroundColor(sheet.glass->contentView()->backgroundColor());
    sheet.glass->contentView()->setBackgroundColor(ink::clear());
    setCorner(*sheet.body, radius);
    sheet.body->setClipsToBounds(true); // a list is there before its card has grown
    sheet.body->setFrame({0, 0, rect.width, rect.height});
    sheet.glass->contentView()->addSubview(sheet.body);
    return sheet;
}

void placeSheet(const Sheet &sheet, const wayland::Rect &rect) {
    place(*sheet.glass, rect);
    place(*sheet.body, {0, 0, rect.width, rect.height});
}

// ---- FocusFrame ----

std::shared_ptr<FocusFrame> FocusFrame::create(View &parent, double radius, const Color &color) {
    auto frame = std::make_shared<FocusFrame>();
    frame->setUserInteractionEnabled(false);
    frame->setBackgroundColor(color);
    setCorner(*frame, radius);
    frame->setHidden(true);
    parent.insertSubview(frame, 0);
    return frame;
}

void FocusFrame::showAt(const ipr::Rect &frame, bool animated) {
    const bool fresh = !std::exchange(shown_, true);
    if (!fresh && target_ == frame) return;
    target_ = frame;
    setHidden(false);
    motion::run(motion::quick, animated && !fresh, [&] { place(*this, toRect(frame)); });
}

void FocusFrame::leave() {
    if (std::exchange(shown_, false)) setHidden(true);
}

// ---- Readout ----

std::shared_ptr<Readout> Readout::create(double points, FontWeight weight, const Color &color, bool alignsRight) {
    auto view = std::make_shared<Readout>();
    view->setUserInteractionEnabled(false);
    view->points_ = points;
    view->weight_ = weight;
    view->color_ = color;
    view->alignsRight_ = alignsRight;
    const auto probe = makeLabel(points, weight, color);
    for (char c = '0'; c <= '9'; ++c) {
        probe->setText(std::string(20, c)); // the size of a label is rounded up
        view->digit_ = std::max(view->digit_, probe->sizeThatFits({1000, 100}).width / 20);
    }
    return view;
}

void Readout::setText(const std::string &text) {
    if (text_ == text) return;
    text_ = text;
    used_ = 0;
    width_ = 0;
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    // A label by itself is measured without the spaces at its ends
    const auto probe = makeLabel(points_, weight_, color_);
    const auto measure = [&](const std::string &run) {
        probe->setText("|" + run + "|");
        return probe->sizeThatFits({1000, 100}).width;
    };
    const double ends = measure("");
    for (size_t at = 0; at < text.size();) {
        size_t end = at + 1;
        if (!digit(text[at])) while (end < text.size() && !digit(text[end])) ++end;
        if (used_ == parts_.size()) {
            parts_.emplace_back(makeLabel(points_, weight_, color_, TextAlignment::Center), 0);
            addSubview(parts_.back().first);
        }
        auto &[label, width] = parts_[used_++];
        label->setHidden(false);
        // Words start where the number ends: the space after them would push a centered label aside
        label->setTextAlignment(digit(text[at]) ? TextAlignment::Center : TextAlignment::Left);
        const std::string run = text.substr(at, end - at);
        label->setText(run);
        width = digit(text[at]) ? digit_ : std::ceil(measure(run) - ends) + 2.0;
        width_ += width;
        at = end;
    }
    for (size_t i = used_; i < parts_.size(); ++i) parts_[i].first->setHidden(true);
    setNeedsLayout();
}

void Readout::layoutSubviews() {
    double x = alignsRight_ ? bounds().size.width - width_ : 0;
    for (size_t i = 0; i < used_; ++i) {
        parts_[i].first->setFrame({x, 0, parts_[i].second, bounds().size.height});
        x += parts_[i].second;
    }
}

AttributedString notificationMeta(const os_services::Notification &notification, double points, bool withTime) {
    AttributedString out;
    const bool critical = notification.urgency == os_services::Notification::Urgency::Critical;
    if (critical)
        out.append("긴급", {.font = Font::systemFont(points, FontWeight::Semibold), .foregroundColor = ink::coralText(), .paragraphStyle = {}});
    const std::string app = notification.appName.empty() ? "알림" : notification.appName;
    out.append((critical ? " · " : "") + app + (withTime ? " · " + ago(notification.receivedMs, wallClockMs()) : ""),
               {.font = Font::systemFont(points), .foregroundColor = ink::muted(), .paragraphStyle = {}});
    return out;
}

// ---- Switch ----

std::shared_ptr<Switch> Switch::create() {
    auto view = std::make_shared<Switch>();
    setCorner(*view, kHeight / 2);
    view->thumb_ = add(*view, makeFill(ink::white(), kHeight / 2 - 2), {});
    raise(*view->thumb_, 0.20f, 2, 1);
    view->on_ = true;
    view->setOn(false, false);
    return view;
}

void Switch::setOn(bool on, bool animated) {
    if (on_ == on) return;
    on_ = on;
    motion::run(motion::quick, animated, [this] {
        constexpr double inset = 2, side = kHeight - 2 * inset;
        thumb_->setFrame({on_ ? kWidth - inset - side : inset, inset, side, side});
        setBackgroundColor(on_ ? ink::cobalt() : ink::groove());
    });
}

void Switch::touchesEnded(const Touches &touches, const Event &event) {
    const auto self = shared_from_this();
    const bool clicked = isEnabled() && isTracking() && isTouchInside();
    Control::touchesEnded(touches, event);
    if (!clicked) return;
    setOn(!on_, true);
    if (const auto handler = onChange) handler(on_);
}

// ---- Segments ----

namespace {
constexpr double kSegmentInset = 4;
} // namespace

std::shared_ptr<Segments> Segments::create(const std::vector<std::string> &titles, double width) {
    auto view = std::make_shared<Segments>();
    view->segment_ = (width - 2 * kSegmentInset) / double(titles.size());
    setCorner(*view, corner::inner);
    view->setBackgroundColor(ink::subtle());
    view->plate_ = makeFill(ink::raised(), corner::chip);
    raise(*view->plate_, 0.10f, 2, 1);
    view->addSubview(view->plate_);
    for (size_t i = 0; i < titles.size(); ++i) {
        const auto frame = view->frameOf(i);
        auto tile = add(*view, Tile::create(corner::chip, {ink::clear(), ink::subtle(), ink::hover()}), frame);
        tile->onClick = [raw = view.get(), i](bool) {
            if (const auto handler = raw->onSelect) handler(i);
        };
        auto label = add(*tile, makeLabel(12, FontWeight::Medium, ink::primary(), TextAlignment::Center), {0, 0, frame.size.width, frame.size.height});
        label->setText(titles[i]);
        view->tiles_.push_back(tile);
        view->labels_.push_back(label);
    }
    return view;
}

ipr::Rect Segments::frameOf(size_t index) const {
    return {kSegmentInset + double(index) * segment_, kSegmentInset, segment_, kHeight - 2 * kSegmentInset};
}

void Segments::select(size_t index, bool animated) {
    if (selected_ == index) return;
    selected_ = index;
    for (size_t i = 0; i < labels_.size(); ++i) labels_[i]->setTextColor(i == index ? ink::primary() : ink::secondary());
    motion::run(motion::quick, animated, [&] { plate_->setFrame(frameOf(index)); });
}

// ---- Fader ----

namespace {
constexpr double kCapWidth = 4, kCapHeight = 18;
} // namespace

std::shared_ptr<Fader> Fader::create(double width, double height) {
    auto fader = std::make_shared<Fader>();
    fader->width_ = width;
    fader->height_ = height;
    // Left 42pt cradles the embedded circular icon badge; right 12pt cushions the end of the capsule
    fader->scale_ = {height + 2.0, std::max(1.0, width - height - 14.0)};
    setCorner(*fader, height / 2);
    fader->setBackgroundColor(ink::well());
    fader->setClipsToBounds(true);
    fader->fill_ = add(*fader, makeFill(ink::sliderFill(), height / 2), {});
    fader->thumb_ = add(*fader, makeFill(ink::cobalt(), kCapWidth / 2), {});
    raise(*fader->thumb_, 0.18f, 2, 1);
    fader->arrange(false);
    return fader;
}

void Fader::show(double value, bool available, bool dimmed, bool animated) {
    setEnabled(available);
    const bool dimChanged = dimmed_ != dimmed;
    dimmed_ = dimmed;
    fill_->setBackgroundColor(dimmed ? ink::sliderDim() : ink::sliderFill());
    thumb_->setBackgroundColor(dimmed ? ink::muted() : ink::cobalt());
    // The pointer knows better than the last reading
    if (isTracking() || (!dimChanged && std::abs(value - value_) < 1e-4)) return;
    value_ = value;
    arrange(animated);
}

void Fader::arrange(bool animated) {
    const double x = scale_.position(value_);
    const bool empty = value_ <= 0.005;
    const double fillWidth = empty ? 0.0 : std::clamp(x + 12.0, height_, width_);
    const double capX = std::clamp(fillWidth - 11.0, height_ - 6.0, width_ - 11.0);
    motion::run(motion::quick, animated, [&] {
        place(*fill_, {0, 0, fillWidth, height_});
        fill_->setAlpha(empty ? 0 : 1);
        place(*thumb_, {capX, (height_ - kCapHeight) / 2, kCapWidth, kCapHeight});
        thumb_->setAlpha(empty ? 0 : dimmed_ ? 0.55f : 0.92f);
    });
}

void Fader::scrub(double value, bool animated) {
    value = std::clamp(value, minimum, 1.0);
    if (value == value_) return;
    value_ = value;
    arrange(animated);
    if (onChange) onChange(value_);
}

void Fader::setHeld(bool held) {
    const double scale = held ? 1.18 : 1;
    motion::run(motion::press, true, [&] { thumb_->setTransform(ipr::Transform3D::scale(scale, scale)); });
}

void Fader::stateDidChange() {
    Control::stateDidChange();
    setAlpha(isEnabled() ? 1 : 0.42f);
}

bool Fader::beginTracking(const std::shared_ptr<Touch> &touch, const Event &) {
    const auto point = touch->locationInView(shared_from_this());
    if (!point) return false;
    grip_ = point->x - scale_.position(value_);
    setHeld(true);
    if (std::abs(grip_) > 16) {
        grip_ = 0;
        scrub(scale_.valueAt(point->x), true);
    }
    return true;
}

bool Fader::continueTracking(const std::shared_ptr<Touch> &touch, const Event &) {
    if (const auto point = touch->locationInView(shared_from_this())) scrub(scale_.valueAt(point->x - grip_), false);
    return true;
}

void Fader::endTracking(const std::shared_ptr<Touch> &touch, const Event &event) {
    Control::endTracking(touch, event);
    // A flick can end before it was seen to move
    if (const auto point = touch->locationInView(shared_from_this())) scrub(scale_.valueAt(point->x - grip_), false);
    setHeld(false);
}

void Fader::cancelTracking(const Event *event) {
    Control::cancelTracking(event);
    setHeld(false);
}

// ---- ResultRow ----

ResultRow::ResultRow(double width)
    : width_(width),
      tile_(Tile::create(corner::tile, {ink::clear(), ink::clear(), ink::subtle()})), icon_(IconView::create()),
      title_(makeLabel(13.5, FontWeight::Medium, ink::primary())), detail_(makeLabel(12, FontWeight::Regular, ink::secondary())),
      note_(makeLabel(12, FontWeight::Medium, ink::muted(), TextAlignment::Right)) {
    for (const auto &view : std::initializer_list<std::shared_ptr<View>>{icon_, title_, detail_, note_}) tile_->addSubview(view);
    constexpr double iconSize = 26;
    icon_->setFrame({10, (kHeight - iconSize) / 2, iconSize, iconSize});
}

void ResultRow::show(const Entry &entry, const std::string &note, bool accentNote) {
    title_->setText(entry.title);
    detail_->setText(entry.detail == entry.title ? "" : entry.detail);
    note_->setTextColor(accentNote ? ink::cobaltText() : ink::muted());
    note_->setText(note);
    constexpr double left = 48;
    double right = width_ - 14;
    if (const double size = note.empty() ? 0 : textWidth(*note_); size > 0) {
        note_->setFrame({right - size, 0, size, kHeight});
        right -= size + 12;
    }
    const double room = right - left, title = std::min(textWidth(*title_) + 1, room);
    const double kept = detail_->text().empty() ? title : std::min(title, room * 0.72);
    title_->setFrame({left, 0, kept, kHeight});
    detail_->setFrame({left + kept + 8, 0, std::max(0.0, room - kept - 8), kHeight});
}

} // namespace os_shell::menus
