#include "os_shell/menus/start_menu_panel.hpp"

#include "kit.hpp"
#include "model.hpp"
#include "os_shell/bar/bar_model.hpp"
#include "panel_surface.hpp"

#include "Path/Path.h"
#include "Scene/ImageContent.h"
#include "Scene/ShapeLayer.h"
#include "UiUi/Gestures/TapGestureRecognizer/TapGestureRecognizer.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Menus/Action/Action.h"
#include "UiUi/Menus/ContextMenuInteraction/ContextMenuInteraction.h"
#include "UiUi/Text/StringLayout/StringLayout.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/CollectionViewCompositionalLayout/CollectionViewCompositionalLayout.h"
#include "UiUi/Views/CollectionViewDiffableDataSource/CollectionViewDiffableDataSource.h"
#include "UiUi/VisualEffects/GlassEffect.h"
#include "UiUiLinux/LinuxTextField.h"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <unordered_set>
#include <utility>

namespace os_shell {
namespace {
using namespace menus;
using namespace uiui;

// ---- Measures ----

// One sheet of glass at the start of the bar. Everything read on it begins at 24: the search symbol, titles, icons.
// Names of rows and what is typed begin at 56, and what can be done ends at 472.
constexpr double kWidth = 496, kHeight = 620, kRadius = 32;
constexpr int32_t kBeside = 12, kEnd = 16; // from the bar; from the screen's other edges
constexpr double kEdge = 24, kName = 56, kFieldY = 20, kFieldHeight = 48;
constexpr double kPageY = kFieldY + kFieldHeight, kPageInset = 16; // the page's first line is at 84
// What a row answers to begins 8 before what is read, so a selection does not move the left edge
constexpr double kHit = 8, kRowX = kEdge - kHit, kRowWidth = kWidth - 2 * kRowX;
constexpr double kRow = 48, kTitle = 28, kGroup = 24;
constexpr size_t kColumns = 4;
constexpr double kTileWidth = 106, kTileHeight = 84, kTileGap = 8;
constexpr double kAgentGap = 8, kWord = 40;
constexpr double kDot = 4, kDotRoom = 8; // the mark behind a selected name: 4 of air and 4 of ink

// ---- Inks ----

// By the tone of what is behind the glass, not by the desktop's theme. Never a system label color, which turns vibrant.
Color token(unsigned light, unsigned dark, float alpha = 1) {
    const auto hex = [alpha](unsigned value) {
        return Color(float(value >> 16 & 255) / 255, float(value >> 8 & 255) / 255, float(value & 255) / 255, alpha);
    };
    return Color::dynamic([light = hex(light), dark = hex(dark)](const TraitCollection &traits) {
        return traits.userInterfaceStyle == UserInterfaceStyle::Dark ? dark : light;
    });
}

// One object per color: views compare dynamic colors by identity.
const Color kInk = token(0x201b18, 0xfff9f1);
const Color kSub = token(0x483c35, 0xe9dbcd);
const Color kPoint = token(0x8d3c1c, 0xffc297);
const Color kSupport = token(0xe6dccd, 0x413933);
const Color kHover = token(0x201b18, 0xfff9f1, .05f), kPress = token(0x201b18, 0xfff9f1, .09f);
const Color kChosen = token(0x8d3c1c, 0xffc297, .07f), kChosenHover = token(0x8d3c1c, 0xffc297, .095f),
            kChosenPress = token(0x8d3c1c, 0xffc297, .12f);
const Color kNothing = Color::clear();

// ---- Motion, in seconds ----

constexpr double kEnter = .16, kLeave = .11, kPointerIn = .08, kPointerOut = .11;
constexpr double kRise = 6;

// From where it is now, so that a change of mind has no jump
void ease(double seconds, bool animated, const std::function<void()> &change) {
    if (animated) View::animate(seconds, 0, {AnimationCurve::EaseOut, 1, false, false, false, true}, change);
    else View::performWithoutAnimation(change);
}

// ---- Type ----

// The real faces of Pretendard: the system font has the same one for Regular and Medium here.
const Font &face(double points, FontWeight weight) {
    static std::map<std::pair<double, int>, Font> faces;
    const auto [found, added] = faces.try_emplace({points, int(weight)});
    if (added) {
        const auto named = Font::named(weight == FontWeight::Semibold ? "Pretendard-SemiBold"
                                       : weight == FontWeight::Medium ? "Pretendard-Medium"
                                                                      : "Pretendard-Regular",
                                       points);
        found->second = named ? *named : Font::systemFont(points, weight);
    }
    return found->second;
}

double scaleOf(const View &view) { return std::max(1.0, view.traitCollection().displayScale); }
ipr::Rect frameOf(const View &view) {
    const auto center = view.center();
    const auto size = view.bounds().size;
    return {center.x - size.width / 2, center.y - size.height / 2, size.width, size.height};
}
double snap(double value, double scale) { return std::round(value * scale) / scale; }

// Glass promises nothing about the luminance under one stroke. A single pixel of the opposite tone around the drawn
// shape keeps every edge readable (WCAG technique G18) and disappears where the glass is calm. No plate, no shadow.
class Support final : public ipr::ImageSource {
public:
    static constexpr size_t kPad = 2;

    // Of what a label or an image view shows; null when that is nothing
    static std::shared_ptr<const Image> around(View &drawn, double scale) {
        const auto content = std::dynamic_pointer_cast<ipr::ImageContent>(drawn.layer()->content());
        if (!content || !content->source()) return nullptr;
        const auto size = content->source()->pixelSize();
        const auto width = size_t(std::ceil(size.width)), height = size_t(std::ceil(size.height));
        std::vector<uint8_t> pixels;
        if (!width || !height || !content->source()->rasterize(width, height, size, pixels)) return nullptr;
        const auto color = kSupport.components(drawn.traitCollection());
        return Image::fromSource(std::make_shared<Support>(pixels, width, height, color), scale);
    }

    Support(const std::vector<uint8_t> &shape, size_t width, size_t height, ipr::Color color)
        : width_(width + 2 * kPad), height_(height + 2 * kPad), pixels_(width_ * height_ * 4) {
        const auto coverage = [&](size_t x, size_t y) {
            return x < kPad || y < kPad || x >= width + kPad || y >= height + kPad
                       ? 0.f
                       : float(shape[((y - kPad) * width + x - kPad) * 4 + 3]);
        };
        for (size_t y = 1; y + 1 < height_; ++y)
            for (size_t x = 1; x + 1 < width_; ++x) {
                const float side = std::max({coverage(x, y), coverage(x - 1, y), coverage(x + 1, y),
                                             coverage(x, y - 1), coverage(x, y + 1)});
                const float corner = std::max({coverage(x - 1, y - 1), coverage(x + 1, y - 1),
                                               coverage(x - 1, y + 1), coverage(x + 1, y + 1)});
                const float alpha = std::max(side, corner * .6f) * float(color.alpha);
                auto *pixel = &pixels_[(y * width_ + x) * 4];
                pixel[0] = uint8_t(std::lround(alpha * float(color.blue)));
                pixel[1] = uint8_t(std::lround(alpha * float(color.green)));
                pixel[2] = uint8_t(std::lround(alpha * float(color.red)));
                pixel[3] = uint8_t(std::lround(alpha));
            }
    }

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool rasterize(size_t width, size_t height, ipr::Size size, std::vector<uint8_t> &pixels) const override {
        if (size != pixelSize() || width < width_ || height < height_) return false;
        pixels.assign(width * height * 4, 0);
        for (size_t y = 0; y < height_; ++y)
            std::copy_n(&pixels_[y * width_ * 4], width_ * 4, &pixels[y * width * 4]);
        return true;
    }

private:
    size_t width_, height_;
    std::vector<uint8_t> pixels_;
};

// Shows the support of another view behind it
class SupportView final : public View {
public:
    SupportView() { setUserInteractionEnabled(false); }
    // `drawn` has its frame in this view's coordinates, moved by `offset`
    void follow(View &drawn, ipr::Point offset = {}) {
        if (!image_->superview()) addSubview(image_);
        drawn.layoutIfNeeded();
        const auto content = drawn.layer()->content();
        const double scale = scaleOf(drawn);
        if (content != content_ || !content) {
            content_ = content;
            image_->setImage(Support::around(drawn, scale));
        }
        const auto origin = frameOf(drawn).origin;
        const double pad = Support::kPad / scale;
        const auto size = image_->image() ? image_->image()->size() : ipr::Size{};
        image_->setFrame({origin.x + offset.x - pad, origin.y + offset.y - pad, size.width, size.height});
    }

private:
    std::shared_ptr<ImageView> image_ = std::make_shared<ImageView>();
    std::shared_ptr<ipr::LayerContent> content_;
};

// Words on the glass. The view reserves the room of the mark behind them whether it is there or not.
class Ink final : public View {
public:
    static std::shared_ptr<Ink> create(double points, double line, const Color &color, size_t lines = 1,
                                       TextAlignment alignment = TextAlignment::Left) {
        auto view = std::make_shared<Ink>();
        view->setUserInteractionEnabled(false);
        view->points_ = points;
        view->line_ = line;
        view->color_ = color;
        view->alignment_ = alignment;
        view->label_->setNumberOfLines(lines);
        for (const auto &child : std::initializer_list<std::shared_ptr<View>>{view->support_, view->label_, view->under_, view->dot_})
            view->addSubview(child);
        view->under_->setBackgroundColor(kSupport);
        view->dot_->setBackgroundColor(kPoint);
        view->under_->setHidden(true);
        view->dot_->setHidden(true);
        return view;
    }

    void set(std::string text, FontWeight weight = FontWeight::Medium, bool dot = false) {
        if (text == text_ && weight == weight_ && dot == wantsDot_ && label_->attributedText()) return;
        text_ = std::move(text);
        weight_ = weight;
        wantsDot_ = dot;
        label_->setAttributedText(AttributedString(text_, attributes()));
        setNeedsLayout();
    }

    double width() const { return label_->sizeThatFits({10000, 100}).width; }
    // Of the words themselves, inside a width
    double height(double width) const { return label_->sizeThatFits({width, 1000}).height; }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        const auto size = bounds().size;
        if (size.width < 1 || size.height < 1) return;
        const double scale = scaleOf(*this);
        View::performWithoutAnimation([&] {
            // Lines start at the top; one line alone lies in the middle
            const double height = label_->numberOfLines() == 1 ? size.height : std::min(size.height, this->height(size.width));
            label_->setFrame({0, 0, size.width, height});
            support_->setFrame(bounds());
            support_->follow(*label_);
            placeDot(size.width, height, scale);
        });
    }

    void traitCollectionDidChange(const TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    TextAttributes attributes() const {
        TextAttributes attributes;
        attributes.font = face(points_, weight_);
        attributes.foregroundColor = color_;
        ParagraphStyle paragraph;
        paragraph.alignment = alignment_;
        paragraph.lineBreakMode = LineBreakMode::TruncatingTail;
        paragraph.minimumLineHeight = paragraph.maximumLineHeight = line_;
        attributes.paragraphStyle = paragraph;
        return attributes;
    }

    // Behind the last stroke, two above the baseline. Never behind an ellipsis.
    void placeDot(double width, double height, double scale) {
        bool shown = false;
        if (wantsDot_ && !text_.empty()) {
            typeset::LayoutConstraints constraints;
            constraints.size = {width, height};
            constraints.maximumNumberOfLines = label_->numberOfLines();
            const auto layout = StringLayout::create(AttributedString(text_, attributes()), traitCollection(), constraints);
            if (layout && !layout->lines().empty() && !layout->isTruncated()) {
                // As the label puts it: in the middle, with the first baseline on a pixel
                const double top = std::floor((height - std::ceil(layout->size().height * scale) / scale) / 2 * scale + .5) / scale;
                const double first = layout->lines().front().baseline.y;
                const auto &last = layout->lines().back();
                const double baseline = top + snap(first, scale) - first + last.baseline.y;
                const double x = snap(last.baseline.x + last.width + kDotRoom - kDot, scale);
                const double y = snap(baseline - 2 - kDot / 2, scale), pixel = 1 / scale;
                dot_->setFrame({x, y, kDot, kDot});
                setCorner(*dot_, kDot / 2);
                under_->setFrame({x - pixel, y - pixel, kDot + 2 * pixel, kDot + 2 * pixel});
                setCorner(*under_, kDot / 2 + pixel);
                shown = true;
            }
        }
        dot_->setHidden(!shown);
        under_->setHidden(!shown);
    }

    std::string text_;
    double points_ = 0, line_ = 0;
    FontWeight weight_ = FontWeight::Medium;
    Color color_;
    TextAlignment alignment_ = TextAlignment::Left;
    bool wantsDot_ = false;
    std::shared_ptr<SupportView> support_ = std::make_shared<SupportView>();
    std::shared_ptr<Label> label_ = std::make_shared<Label>();
    std::shared_ptr<View> under_ = std::make_shared<View>(), dot_ = std::make_shared<View>();
};

// A symbol in the middle of its box
class Mark final : public View {
public:
    static std::shared_ptr<Mark> create(std::string_view name, double points, const Color &color = kInk) {
        auto view = std::make_shared<Mark>();
        view->setUserInteractionEnabled(false);
        view->addSubview(view->support_);
        view->addSubview(view->glyph_);
        view->glyph_->setContentGravity(ipr::ContentGravity::Center);
        view->glyph_->setTintColor(color);
        view->show(name, points);
        return view;
    }
    void show(std::string_view name, double points) {
        glyph_->setImage(symbol(name, points));
        setNeedsLayout();
    }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        const auto &image = glyph_->image();
        if (!image) return;
        const double scale = scaleOf(*this);
        const auto size = image->size(), box = bounds().size;
        glyph_->setFrame({snap((box.width - size.width) / 2, scale), snap((box.height - size.height) / 2, scale), size.width, size.height});
        support_->setFrame(bounds());
        support_->follow(*glyph_);
    }
    void traitCollectionDidChange(const TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    std::shared_ptr<SupportView> support_ = std::make_shared<SupportView>();
    std::shared_ptr<ImageView> glyph_ = std::make_shared<ImageView>();
};

// Where the keyboard is: a line of 2 around a gap of 2
class FocusRing final : public View {
public:
    static constexpr double kGap = 2, kLine = 2, kOutset = kGap + kLine;
    static std::shared_ptr<FocusRing> create() {
        auto view = std::make_shared<FocusRing>();
        view->setUserInteractionEnabled(false);
        view->setHidden(true);
        view->shape_->setFillColor({0, 0, 0, 0});
        ipr::path::StrokeStyle stroke;
        stroke.width = kLine;
        view->shape_->setStroke(stroke);
        view->layer()->addSublayer(view->shape_);
        return view;
    }
    void around(ipr::Rect rect, double radius) {
        radius_ = radius + kOutset;
        setFrame({rect.origin.x - kOutset, rect.origin.y - kOutset, rect.size.width + 2 * kOutset, rect.size.height + 2 * kOutset});
        setNeedsLayout();
    }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        shape_->setFrame(bounds());
        shape_->setStrokeColor(kPoint.components(traitCollection()));
        const auto size = bounds().size;
        shape_->setPath(ipr::Path::roundedRectangle({kLine / 2, kLine / 2, size.width - kLine, size.height - kLine}, radius_ - kLine / 2).data());
    }
    void traitCollectionDidChange(const TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    double radius_ = 0;
    std::shared_ptr<ipr::ShapeLayer> shape_ = std::make_shared<ipr::ShapeLayer>();
};

// ---- Buttons ----

// A real button that shows nothing at rest but its symbol or its word
class QuietButton final : public Button, public PointerInteractionDelegate {
public:
    static std::shared_ptr<QuietButton> create(std::shared_ptr<View> face, double radius, std::function<void()> action) {
        auto button = std::make_shared<QuietButton>();
        button->fill_ = makeFill(kNothing, radius);
        button->ring_ = FocusRing::create();
        button->face_ = std::move(face);
        button->radius_ = radius;
        button->addSubview(button->fill_);
        button->addSubview(button->ring_);
        button->addSubview(button->face_);
        button->setAction([action = std::move(action)](const auto &) { action(); });
        button->addInteraction(std::make_shared<PointerInteraction>(button));
        return button;
    }
    static std::shared_ptr<QuietButton> icon(std::string_view name, double points, std::function<void()> action) {
        return create(Mark::create(name, points), kWord / 2, std::move(action));
    }

    void setFocused(bool focused) { ring_->setHidden(!focused); }
    bool isFocused() const { return !ring_->isHidden(); }
    void settle() {
        hovered_ = false;
        update(false);
    }

    std::shared_ptr<PointerRegion> regionForRequest(
        PointerInteraction &, const PointerRegionRequest &, const std::shared_ptr<PointerRegion> &region
    ) override {
        return region;
    }
    void willEnterRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &, PointerInteractionAnimator &) override {
        hovered_ = true;
        update(true);
    }
    void willExitRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &, PointerInteractionAnimator &) override {
        hovered_ = false;
        update(true);
    }

protected:
    void layoutSubviews() override {
        Button::layoutSubviews();
        fill_->setFrame(bounds());
        ring_->around(bounds(), radius_);
        const auto size = bounds().size;
        const auto pressed = face_->transform();
        face_->setTransform(ipr::Transform3D::identity);
        face_->setFrame({0, 0, size.width, size.height});
        face_->setTransform(pressed);
    }

    void stateDidChange() override {
        Button::stateDidChange();
        if (pressed_ == isHighlighted()) return;
        pressed_ = isHighlighted();
        // Contact is immediate and only the symbol gives way
        const double scale = pressed_ ? .975 : 1;
        const auto change = [&] { face_->setTransform(ipr::Transform3D::scale(scale, scale)); };
        if (pressed_) View::performWithoutAnimation(change);
        else View::animateSpring(.16, 0, 0, 0, {AnimationCurve::EaseOut, 1, false, false, false, true}, change);
        update(false);
    }

private:
    void update(bool animated) {
        ease(hovered_ ? kPointerIn : kPointerOut, animated,
             [&] { fill_->setBackgroundColor(pressed_ ? kPress : hovered_ ? kHover : kNothing); });
    }

    std::shared_ptr<View> fill_, face_;
    std::shared_ptr<FocusRing> ring_;
    double radius_ = 0;
    bool hovered_ = false, pressed_ = false;
};

// ---- The page ----

enum class Section { Task, Pinned, All, Found, Agent };

struct Item {
    std::string key; // section and id: the same app is pinned and in the list
    Section section;
    Entry entry;
    bool isApp() const { return entry.kind == Entry::Kind::App && !entry.id.empty(); }
};

Item makeItem(Section section, Entry entry) {
    // The agent's id is what is typed, and its row stays the same while that changes
    auto key = std::to_string(int(section)) + ':' + (section == Section::Agent ? std::string() : entry.id);
    return {std::move(key), section, std::move(entry)};
}

struct Look {
    bool chosen = false, hovered = false, pressed = false, focused = false;
    bool operator==(const Look &) const = default;
};

// A tile (icon above its name) or a row (icon, name, value, and one button for everything else)
class AppCell final : public CollectionViewCell {
public:
    static std::shared_ptr<AppCell> create(bool tile) {
        auto cell = std::make_shared<AppCell>();
        cell->tile_ = tile;
        auto &content = *cell->contentView();
        cell->fill_ = makeFill(kNothing, 12);
        cell->ring_ = FocusRing::create();
        cell->icon_ = std::make_shared<ImageView>();
        cell->icon_->setUserInteractionEnabled(false);
        cell->icon_->setContentGravity(ipr::ContentGravity::ResizeAspect);
        cell->letter_ = Ink::create(tile ? 20 : 14, tile ? 26 : 20, kInk, 1, TextAlignment::Center);
        cell->mark_ = Mark::create("message.fill", 18);
        for (const auto &view : std::initializer_list<std::shared_ptr<View>>{cell->fill_, cell->ring_, cell->icon_, cell->letter_, cell->mark_})
            content.addSubview(view);
        const ipr::Rect icon = tile ? ipr::Rect{kHit, 8, 32, 32} : ipr::Rect{kHit, 14, 20, 20};
        for (const auto &view : std::initializer_list<std::shared_ptr<View>>{cell->icon_, cell->letter_, cell->mark_}) view->setFrame(icon);
        if (tile) {
            cell->name_ = Ink::create(14, 20, kInk, 2);
            content.addSubview(cell->name_);
            cell->name_->setFrame({kHit, 44, kNameWidth, 40});
        } else {
            cell->name_ = Ink::create(15, 22, kInk);
            cell->value_ = Ink::create(14, 20, kSub, 1, TextAlignment::Right);
            content.addSubview(cell->name_);
            content.addSubview(cell->value_);
            cell->more_ = QuietButton::icon("ellipsis", 18, [cell = std::weak_ptr(cell)] {
                if (const auto self = cell.lock(); self && self->onMore) self->onMore();
            });
            content.addSubview(cell->more_);
            cell->more_->setFrame({kRowWidth - kWord + 2, (kRow - kWord) / 2, kWord, kWord});
        }
        cell->look_ = Look{true, true, true, true}; // unlike any, so that the first one is drawn
        return cell;
    }

    std::function<void()> onMore;

    void show(const Item &item, std::shared_ptr<const Image> icon) {
        const bool app = item.isApp(), sentence = item.section == Section::Found && !app;
        icon_->setHidden(!icon);
        letter_->setHidden(!app || icon);
        if (app && !icon) letter_->set(firstLetter(item.entry.title), FontWeight::Semibold);
        icon_->setImage(std::move(icon));
        mark_->setHidden(app || sentence);
        title_ = item.entry.title;
        dots_ = app;
        opens_ = app;
        if (!tile_) {
            const bool hasValue = item.section == Section::Task && !item.entry.detail.empty();
            value_->setHidden(!hasValue);
            const double x = sentence ? kHit : kName - kRowX, end = kRowWidth - kHit;
            double width = (app ? kRowWidth - kWord - 4 : end) - x;
            if (hasValue) {
                value_->set(item.entry.detail);
                const double value = std::min(140.0, std::ceil(value_->width()) + 2);
                value_->setFrame({end - value, 0, value, kRow});
                width = end - value - 16 - x;
            }
            name_->setFrame({x, 0, width - kDotRoom, kRow});
        }
        apply(look_, false, true);
    }

    void apply(Look look, bool animated, bool always = false) {
        if (look == look_ && !always) return;
        const bool leaves = look_.hovered && !look.hovered;
        look_ = look;
        name_->set(title_, look.chosen ? FontWeight::Semibold : FontWeight::Medium, look.chosen && dots_);
        if (more_) more_->setHidden(!opens_ || !look.chosen);
        if (tile_) {
            const double height = 44 + (name_->height(kNameWidth) > 24 ? 40 : 20) + 6;
            View::performWithoutAnimation([&] { fill_->setFrame({0, 0, kTileWidth, height}); });
        } else {
            fill_->setFrame({0, 0, kRowWidth, kRow});
        }
        ring_->around(frameOf(*fill_), 12);
        ring_->setHidden(!look.focused);
        ease(leaves ? kPointerOut : kPointerIn, animated, [&] {
            fill_->setBackgroundColor(look.chosen ? (look.pressed ? kChosenPress : look.hovered ? kChosenHover : kChosen)
                                      : look.pressed ? kPress : look.hovered ? kHover : kNothing);
        });
    }

    void setHighlighted(bool highlighted) override {
        CollectionViewCell::setHighlighted(highlighted);
        auto look = look_;
        look.pressed = highlighted;
        apply(look, false);
    }
    const Look &look() const { return look_; }
    const std::shared_ptr<QuietButton> &more() const { return more_; }

private:
    static constexpr double kNameWidth = kTileWidth - kHit - 2 - kDotRoom;
    bool tile_ = false, dots_ = false, opens_ = false;
    std::string title_;
    Look look_;
    std::shared_ptr<View> fill_;
    std::shared_ptr<FocusRing> ring_;
    std::shared_ptr<ImageView> icon_;
    std::shared_ptr<Mark> mark_;
    std::shared_ptr<Ink> letter_, name_, value_;
    std::shared_ptr<QuietButton> more_;
};

class Heading final : public CollectionReusableView {
public:
    void set(const std::string &text) {
        if (!title_->superview()) addSubview(title_);
        title_->set(text, FontWeight::Semibold);
    }

protected:
    void layoutSubviews() override {
        CollectionReusableView::layoutSubviews();
        title_->setFrame({kHit, 0, bounds().size.width - 2 * kHit, bounds().size.height});
    }

private:
    std::shared_ptr<Ink> title_ = Ink::create(18, 26, kInk);
};

// One collection view that scrolls: the agent's work, the pinned apps and all apps, or what was found. Entries keep
// ids, never borrowed DesktopApp pointers, which the service invalidates on each rescan.
class AppPage final : public CollectionViewDelegate, public PointerInteractionDelegate {
public:
    enum class By { Program, Keyboard, Pointer };
    using Source = CollectionViewDiffableDataSource<int, std::string>;

    static std::shared_ptr<AppPage> create(ShellContext &context, IconCache &icons) {
        auto page = std::make_shared<AppPage>(context, icons);
        auto &grid = *page->grid;
        const std::weak_ptr<AppPage> weak = page;
        grid.registerCell("tile", [] { return AppCell::create(true); });
        grid.registerCell("row", [] { return AppCell::create(false); });
        grid.registerSupplementaryViewClass<Heading>("title", "title");
        CollectionViewCompositionalLayoutConfiguration configuration;
        configuration.contentInsetsReference = ContentInsetsReference::None;
        grid.setCollectionViewLayout(std::make_shared<CollectionViewCompositionalLayout>(
            [weak](size_t index, const CollectionLayoutEnvironment &) {
                const auto self = weak.lock();
                return section(self && index < self->sections_.size() ? self->sections_[index] : Section::All);
            },
            configuration
        ));
        page->source_ = Source::make(page->grid, [weak](CollectionView &view, const IndexPath &path, const std::string &key) {
            const auto self = weak.lock();
            return self ? self->cell(view, path, key) : std::shared_ptr<CollectionViewCell>();
        });
        page->source_->setSupplementaryViewProvider([weak](CollectionView &view, const std::string &kind, const IndexPath &path) {
            auto heading = std::static_pointer_cast<Heading>(view.dequeueReusableSupplementaryView(kind, "title", path));
            if (const auto self = weak.lock(); self && path.section < self->sections_.size())
                heading->set(self->sections_[path.section] == Section::Pinned ? "고정한 앱" : "모든 앱");
            return heading;
        });
        grid.setDelegate(page);
        grid.addInteraction(std::make_shared<PointerInteraction>(page));
        // The right button opens an app as a small window, so no menu may take it
        page->secondary_->setButtonMaskRequired(EventButtonMask::Secondary);
        page->secondary_->addTarget(page, &AppPage::secondaryClicked);
        grid.addGestureRecognizer(page->secondary_);
        grid.setClipsToBounds(true);
        grid.setContentInset({kPageInset, 0, 0, 0});
        grid.setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
        grid.setShowsHorizontalScrollIndicator(false);
        grid.setDelaysContentTouches(false);
        grid.topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
        return page;
    }

    AppPage(ShellContext &context, IconCache &icons) : apps_(context.services.apps), icons_(icons) {}

    std::shared_ptr<CollectionView> grid = std::make_shared<CollectionView>(
        std::make_shared<CollectionViewCompositionalLayout>(section(Section::All)));
    std::function<void(size_t)> onOpen, onOpenSmall, onMore, onChosen;
    std::vector<Item> items;
    std::optional<size_t> chosen;

    // `again` draws what stays anew: names, icons and pins may have changed
    void load(std::vector<Item> next, bool again) {
        items = std::move(next);
        index_.clear();
        sections_.clear();
        chosen.reset();
        hovered_.reset();
        Source::Snapshot snapshot;
        for (size_t i = 0; i < items.size(); ++i) {
            const auto &item = items[i];
            index_[item.key] = i;
            if (sections_.empty() || sections_.back() != item.section) {
                sections_.push_back(item.section);
                snapshot.appendSections({int(item.section)});
            }
            snapshot.appendItems({item.key});
        }
        if (again) source_->applySnapshotUsingReloadData(snapshot);
        else source_->apply(snapshot, false);
        grid->layoutIfNeeded();
    }

    void choose(std::optional<size_t> index, By by) {
        if (index && *index >= items.size()) index.reset();
        chosen = index;
        byKeyboard_ = by == By::Keyboard;
        if (by != By::Pointer) {
            hovered_.reset();
            if (index) reveal(*index);
        }
        refresh(by == By::Pointer);
        if (onChosen) onChosen(chosen.value_or(items.size()));
    }

    // The keyboard is on something beside the page
    void setElsewhere(bool elsewhere) {
        elsewhere_ = elsewhere;
        refresh(false);
    }

    std::optional<size_t> first(Section section) const {
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].section == section) return i;
        return {};
    }
    std::optional<size_t> find(const std::string &key) const {
        const auto found = index_.find(key);
        return found == index_.end() ? std::nullopt : std::optional(found->second);
    }

    // To where a section begins, as far as the page goes
    void scrollTo(Section section) {
        const auto index = first(section);
        scroll(index ? rect(*index).origin.y - headOf(section) - kPageInset : -kPageInset);
    }
    void scrollToTop() { scroll(-kPageInset); }

    // Through tiles in the column and through rows one by one
    std::optional<size_t> step(size_t from, Direction direction) const {
        if (from >= items.size()) return {};
        if (direction == Direction::Left) return from > 0 ? std::optional(from - 1) : std::nullopt;
        if (direction == Direction::Right) return from + 1 < items.size() ? std::optional(from + 1) : std::nullopt;
        const auto here = place(from);
        const bool down = direction == Direction::Down;
        // The first of the next line, or the last of the one before
        size_t to = from;
        while (true) {
            if (down ? to + 1 == items.size() : to == 0) return {};
            to += down ? 1 : -1;
            const auto there = place(to);
            if (there.section == here.section && there.line == here.line) continue;
            for (size_t next = to;; next += down ? 1 : -1) { // to the column, as far as the line goes
                const auto at = place(next);
                if (at.section != there.section || at.line != there.line) return to;
                to = next;
                if (at.column == here.column || (down ? next + 1 == items.size() : next == 0)) return to;
                if (!down && at.column < here.column) return to;
            }
        }
    }

    ipr::Rect rect(size_t index) const {
        double y = 0;
        for (const Section section : sections_) {
            const auto begin = *first(section);
            const size_t count = size_t(std::count_if(items.begin(), items.end(), [&](const auto &item) { return item.section == section; }));
            y += headOf(section);
            if (section == items[index].section) {
                const size_t at = index - begin;
                if (section == Section::Pinned)
                    return {kRowX + double(at % kColumns) * (kTileWidth + kTileGap), y + double(at / kColumns) * (kTileHeight + kTileGap), kTileWidth, kTileHeight};
                return {kRowX, y + double(at) * kRow, kRowWidth, kRow};
            }
            y += section == Section::Pinned ? double((count + kColumns - 1) / kColumns) * (kTileHeight + kTileGap) - kTileGap : double(count) * kRow;
            y += section == Section::Found ? 0 : kGroup;
        }
        return {};
    }

    double contentHeight() const {
        if (items.empty()) return 0;
        const auto last = rect(items.size() - 1);
        return last.origin.y + last.size.height;
    }

    std::shared_ptr<AppCell> cellAt(size_t index) const {
        if (index >= items.size()) return {};
        const auto path = source_->indexPathForItemIdentifier(items[index].key);
        return path ? std::dynamic_pointer_cast<AppCell>(grid->cellForItemAtIndexPath(*path)) : nullptr;
    }

    void reset() {
        hovered_.reset();
        filter_.reset();
        elsewhere_ = byKeyboard_ = false;
    }

private:
    struct Place {
        Section section;
        size_t line, column;
    };
    Place place(size_t index) const {
        const auto section = items[index].section;
        const size_t at = index - *first(section);
        return section == Section::Pinned ? Place{section, at / kColumns, at % kColumns} : Place{section, at, 0};
    }

    static double headOf(Section section) {
        return section == Section::Pinned || section == Section::All ? kTitle : section == Section::Agent ? kAgentGap : 0;
    }

    static std::shared_ptr<CollectionLayoutSection> section(Section kind) {
        using Dimension = CollectionLayoutDimension;
        const bool tiles = kind == Section::Pinned;
        const auto height = Dimension::absolute(tiles ? kTileHeight : kRow);
        const auto item = CollectionLayoutItem::make({tiles ? Dimension::absolute(kTileWidth) : Dimension::fractionalWidth(1), height});
        const auto group = CollectionLayoutGroup::horizontal({Dimension::fractionalWidth(1), height}, item, tiles ? kColumns : 1);
        if (tiles) group->setInterItemSpacing(CollectionLayoutSpacing::fixed(kTileGap));
        const auto section = CollectionLayoutSection::make(group);
        section->setInterGroupSpacing(tiles ? kTileGap : 0);
        section->setContentInsets({kind == Section::Agent ? kAgentGap : 0, kRowX,
                                   kind == Section::Pinned || kind == Section::Task ? kGroup : 0, kRowX});
        if (kind == Section::Pinned || kind == Section::All)
            section->setBoundarySupplementaryItems({CollectionLayoutBoundarySupplementaryItem::make(
                {Dimension::fractionalWidth(1), Dimension::absolute(kTitle)}, "title", RectAlignment::Top)});
        return section;
    }

    std::shared_ptr<CollectionViewCell> cell(CollectionView &view, const IndexPath &path, const std::string &key) {
        const auto index = find(key);
        const bool tile = index && items[*index].section == Section::Pinned;
        auto cell = view.dequeueReusableCell<AppCell>(tile ? "tile" : "row", path);
        if (!index) return cell;
        const auto &item = items[*index];
        cell->show(item, item.isApp() ? icons_.app(item.entry.id, tile ? 32 : 20, scaleOf(view)) : nullptr);
        cell->onMore = [weak = std::weak_ptr(std::static_pointer_cast<AppPage>(view.delegate())), key] {
            if (const auto self = weak.lock())
                if (const auto at = self->find(key)) self->onMore(*at);
        };
        cell->apply(lookOf(*index), false);
        return cell;
    }

    Look lookOf(size_t index) const {
        const bool isChosen = chosen == index;
        return {.chosen = isChosen && !elsewhere_, .hovered = hovered_ == index, .focused = isChosen && byKeyboard_ && !elsewhere_};
    }

    void refresh(bool animated) {
        for (const auto &path : grid->indexPathsForVisibleItems()) {
            const auto key = source_->itemIdentifierForIndexPath(path);
            const auto index = key ? find(*key) : std::nullopt;
            const auto cell = std::dynamic_pointer_cast<AppCell>(grid->cellForItemAtIndexPath(path));
            if (!cell || !index) continue;
            auto look = lookOf(*index);
            look.pressed = cell->isHighlighted();
            cell->apply(look, animated);
        }
    }

    void scroll(double y) {
        grid->setContentOffset({0, std::clamp(y, grid->minimumContentOffset().y, std::max(grid->minimumContentOffset().y, grid->maximumContentOffset().y))});
        grid->layoutIfNeeded();
    }

    // No further than it takes, and with the title of the section when it is the first line of it
    void reveal(size_t index) {
        const auto frame = rect(index);
        const auto section = items[index].section;
        const double top = frame.origin.y - (place(index).line == 0 ? headOf(section) : 0) - kPageInset;
        const double bottom = frame.origin.y + frame.size.height + FocusRing::kOutset - grid->bounds().size.height;
        const double y = grid->contentOffset().y;
        if (y > top) scroll(top);
        else if (y < bottom) scroll(bottom);
    }

    bool canOpen(size_t index) const { return index < items.size() && (items[index].isApp() || items[index].section != Section::Found); }

    std::optional<size_t> indexAt(ipr::Point point) const {
        const auto path = grid->indexPathForItemAtPoint(point);
        const auto key = path ? source_->itemIdentifierForIndexPath(*path) : std::nullopt;
        const auto index = key ? find(*key) : std::nullopt;
        return index && canOpen(*index) ? index : std::nullopt;
    }

    bool shouldHighlightItemAtIndexPath(CollectionView &, const IndexPath &path) override {
        const auto key = source_->itemIdentifierForIndexPath(path);
        const auto index = key ? find(*key) : std::nullopt;
        return index && canOpen(*index);
    }
    bool implementsPrimaryAction() const override { return true; }
    void performPrimaryActionForItemAtIndexPath(CollectionView &, const IndexPath &path) override {
        const auto key = source_->itemIdentifierForIndexPath(path);
        const auto index = key ? find(*key) : std::nullopt;
        if (index && canOpen(*index)) onOpen(*index);
    }

    void secondaryClicked() {
        const auto point = secondary_->locationInView(grid);
        const auto index = point ? indexAt(*point) : std::nullopt;
        if (index && items[*index].isApp()) onOpenSmall(*index);
    }

    std::shared_ptr<PointerRegion> regionForRequest(
        PointerInteraction &, const PointerRegionRequest &request, const std::shared_ptr<PointerRegion> &
    ) override {
        const auto index = indexAt(request.location);
        // What moves under a still pointer does not take the selection from the keyboard
        const auto point = grid->convertPointToView(request.location, grid->window());
        const bool moved = point && filter_.moved(*point);
        if (!index) return {};
        if (moved && hovered_ != index) {
            hovered_ = index;
            elsewhere_ = false;
            choose(index, By::Pointer);
        }
        return PointerRegion::regionWithRect(rect(*index), items[*index].key);
    }
    void willExitRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &region, PointerInteractionAnimator &) override {
        if (!hovered_ || (*hovered_ < items.size() && items[*hovered_].key != region->identifier())) return;
        hovered_.reset();
        refresh(true);
    }

    void scrollViewDidScroll(ScrollView &view) override {
        // Only while something passes below the field
        view.topEdgeEffect().setHidden(view.contentOffset().y <= view.minimumContentOffset().y + .5);
    }

    os_services::DesktopAppsService *apps_;
    IconCache &icons_;
    std::shared_ptr<Source> source_;
    std::shared_ptr<TapGestureRecognizer> secondary_ = std::make_shared<TapGestureRecognizer>();
    std::map<std::string, size_t> index_;
    std::vector<Section> sections_;
    HoverFilter filter_;
    std::optional<size_t> hovered_;
    bool byKeyboard_ = false, elsewhere_ = false;
};

// The menu of the button behind a row's name. It comes out of a point, by the pointer and by the keyboard.
class MoreMenu final : public ContextMenuInteraction {
public:
    using ContextMenuInteraction::ContextMenuInteraction;
    bool open(const std::shared_ptr<ContextMenuConfiguration> &configuration) { return presentMenuForConfiguration(configuration); }
    ContextMenuInteractionAppearance menuAppearance() const override { return ContextMenuInteractionAppearance::Compact; }

protected:
    std::vector<detail::contextMenu::ClickInteractionDriverKind> interactionDrivers() const override { return {}; }
};

class MenuEnd final : public ContextMenuInteractionDelegate {
public:
    std::function<void()> onEnd;
    std::shared_ptr<ContextMenuConfiguration> configurationForMenuAtLocation(ContextMenuInteraction &, ipr::Point) override { return {}; }
    void willEnd(ContextMenuInteraction &, const ContextMenuConfiguration &) override {
        if (onEnd) onEnd();
    }
};

// What is behind the strokes of a text field: it follows the field's own labels, wherever it scrolled them to
class FieldSupport final : public View {
public:
    explicit FieldSupport(std::shared_ptr<LinuxTextField> field) : field_(std::move(field)) {
        setUserInteractionEnabled(false);
        setClipsToBounds(true);
    }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        field_->layoutIfNeeded();
        size_t used = 0;
        visit(*field_, {0, 0}, used);
        for (; used < supports_.size(); ++used) supports_[used]->setHidden(true);
    }
    void traitCollectionDidChange(const TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        setNeedsLayout();
    }

private:
    void visit(View &view, ipr::Point origin, size_t &used) {
        for (const auto &child : view.allSubviews()) {
            if (child->isHidden()) continue;
            if (const auto label = std::dynamic_pointer_cast<Label>(child)) {
                if (used == supports_.size()) {
                    supports_.push_back(std::make_shared<SupportView>());
                    addSubview(supports_.back());
                }
                supports_[used]->setHidden(false);
                supports_[used]->setFrame(bounds());
                supports_[used++]->follow(*label, origin);
            } else {
                const auto at = frameOf(*child).origin;
                visit(*child, {origin.x + at.x, origin.y + at.y}, used);
            }
        }
    }

    std::shared_ptr<LinuxTextField> field_;
    std::vector<std::shared_ptr<SupportView>> supports_;
};

// The pin that stands for an app: a window class may name one too
std::optional<std::string> pinOf(const os_services::DesktopAppsService &apps, const std::string &id) {
    for (const auto &pin : apps.pinnedIds()) {
        const auto *app = apps.byId(pin);
        if (!app || app->noDisplay) app = apps.forWindowClass(pin);
        if (app && app->id == id) return pin;
    }
    return {};
}

std::vector<Item> browse(const os_services::DesktopAppsService *apps, const std::optional<Entry> &task) {
    std::vector<Item> items;
    if (task) items.push_back(makeItem(Section::Task, *task));
    if (!apps) return items;
    // Only what is pinned: with nothing there the title goes too
    std::unordered_set<std::string> seen;
    for (const auto &id : apps->pinnedIds()) {
        const auto *app = apps->byId(id);
        if (!app || app->noDisplay) app = apps->forWindowClass(id);
        if (app && !app->noDisplay && seen.insert(app->id).second) items.push_back(makeItem(Section::Pinned, appEntry(*app)));
    }
    for (const auto *app : apps->apps()) items.push_back(makeItem(Section::All, appEntry(*app)));
    return items;
}

std::vector<Item> search(std::string_view query, const os_services::DesktopAppsService *apps) {
    std::vector<Item> items;
    auto entries = startMenuResults(query, apps, kStartResults);
    if (entries.size() <= 1) items.push_back(makeItem(Section::Found, {.id = {}, .title = "일치하는 앱이 없습니다", .detail = {}, .icon = {}}));
    for (auto &entry : entries) {
        const bool agent = entry.kind == Entry::Kind::Agent;
        if (agent) entry.title = "에이전트에 질문하기";
        items.push_back(makeItem(agent ? Section::Agent : Section::Found, std::move(entry)));
    }
    return items;
}

} // namespace

struct StartMenuPanel::Impl {
    explicit Impl(ShellContext &context)
        : context_(context), icons_(context), light_(context.isLight()), deadline_(context.app.loop(), [this] { hideNow(); }) {}
    ~Impl() { *alive_ = false; }

    ShellContext &context_;
    IconCache icons_;
    bool light_, visible_ = false, searching_ = false;
    bool picked_ = false; // the user chose an app, which stays chosen while more is typed
    unsigned generation_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    std::string query_;
    std::optional<Entry> task_;
    std::shared_ptr<VisualEffectView> glass_;
    std::shared_ptr<View> body_, anchor_;
    std::shared_ptr<LinuxTextField> field_;
    std::shared_ptr<FieldSupport> support_;
    std::shared_ptr<AppPage> page_;
    std::shared_ptr<QuietButton> clear_;
    std::vector<std::shared_ptr<QuietButton>> system_;
    struct Word {
        std::shared_ptr<QuietButton> button;
        std::function<void()> action;
    };
    std::vector<Word> words_;
    std::optional<size_t> word_;
    std::string wordsOf_;
    std::shared_ptr<View> wordsView_;
    std::shared_ptr<MoreMenu> menu_;
    std::shared_ptr<MenuEnd> menuEnd_ = std::make_shared<MenuEnd>();
    std::unique_ptr<PanelSurface> surface_;
    wayland::Timer deadline_;
    Connections connections_;

    bool visible() const { return visible_ && surface_ && surface_->isPresented(); }

    // Beside the start of the bar, wherever that is, and never taller than the screen has room for
    wayland::LayerConfig placement() const {
        using namespace wayland;
        const auto *system = context_.services.system;
        const auto prefs = system ? system->barPrefs() : os_services::BarPrefs{};
        const bool side = prefs.edge == "left" || prefs.edge == "right";
        double height = kHeight;
        if (const auto outputs = context_.app.outputs(); !outputs.empty()) {
            const OutputInfo *output = &outputs.front();
            if (const auto *hypr = context_.services.hypr)
                for (const auto &monitor : hypr->monitors())
                    for (const auto &candidate : outputs)
                        if (monitor.focused && candidate.name == monitor.name) output = &candidate;
            height = std::min(kHeight, double(output->size.height) - (side ? 0 : bar::barDepth(false)) - 2 * kEnd);
        }
        auto config = panels::startMenu({int32_t(kWidth), std::max(240, int32_t(height) / 2 * 2)});
        config.keyboard = KeyboardInteractivity::Exclusive;
        config.margins = {};
        if (prefs.edge == "left" || prefs.edge == "right") {
            config.anchors = AnchorTop | (prefs.edge == "left" ? AnchorLeft : AnchorRight);
            config.margins.top = kEnd;
            (prefs.edge == "left" ? config.margins.left : config.margins.right) = kBeside;
        } else {
            config.anchors = AnchorLeft | (prefs.edge == "top" ? AnchorTop : AnchorBottom);
            config.margins.left = kEnd;
            (prefs.edge == "top" ? config.margins.top : config.margins.bottom) = kBeside;
        }
        return clearOfBar(std::move(config), prefs);
    }

    void initialize() {
        surface_ = std::make_unique<PanelSurface>(context_, placement(), [this](View &root) { build(root); }, std::nullopt);
        auto &host = surface_->host();
        host.setGlassProfile(glass_, wayland::GlassProfile::Regular);
        host.setAdaptiveAppearance(true);
        // The compositor draws the cursor, and its real pointer drives every hover
        host.windowScene()->setPlatformPointerHovers(true);
        host.windowScene()->setDrawsPointer(false);
        host.windowScene()->setPointerLocked(false);
        host.setKeyHandler([this](const wayland::KeyInput &event) { return key(event); });
        surface_->setAppearance(light_);
        surface_->onHidden = surface_->onClosed = [this] {
            visible_ = false;
            deadline_.stop();
            page_->reset();
            std::unordered_set<std::string> keep;
            if (const auto *apps = context_.services.apps)
                keep.insert(apps->pinnedIds().begin(), apps->pinnedIds().end());
            icons_.pruneExcept(keep);
        };
        if (auto *apps = context_.services.apps) {
            const auto refresh = [this] {
                icons_.clear();
                if (visible()) reload(true, true);
            };
            connections_.on(apps->changed, refresh);
            connections_.on(apps->iconThemeChanged, refresh);
        }
        if (auto *agent = context_.services.agent)
            connections_.on(agent->changed, [this] {
                if (visible() && updateTask() && !searching_) reload(true, true);
            });
    }

    void build(View &root) {
        glass_ = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(GlassEffectStyle::Regular));
        glass_->setContinuousCornerRadius(kRadius);
        glass_->setFrame({0, 0, kWidth, kHeight});
        root.addSubview(glass_);
        body_ = std::make_shared<View>();
        body_->setFrame({0, 0, kWidth, kHeight});
        glass_->contentView()->addSubview(body_);

        page_ = AppPage::create(context_, icons_);
        body_->addSubview(page_->grid);
        page_->onOpen = [this](size_t index) { activate(index); };
        page_->onOpenSmall = [this](size_t index) { launch(page_->items[index].entry.id, os_services::LaunchMode::Floating); };
        page_->onMore = [this](size_t index) { openMenu(index); };
        page_->onChosen = [this](size_t index) { chosen(index); };

        field_ = std::make_shared<LinuxTextField>();
        field_->setFont(face(15, FontWeight::Medium));
        field_->setTextColor(kInk);
        field_->setPlaceholder("앱 찾기");
        field_->setPlaceholderColor(kSub);
        field_->setTintColor(kPoint);
        field_->setContentInsets({0, kName - kEdge, 0, 0});
        field_->setOnChange([this](LinuxTextField &field) {
            support_->setNeedsLayout();
            if (visible() && query_ != field.displayText()) reload(false, false);
        });
        // The field commits the syllable being composed before it submits
        field_->setOnSubmit([this](LinuxTextField &) { submit(); });
        field_->setOnCancel([this](LinuxTextField &) { close(); });
        support_ = std::make_shared<FieldSupport>(field_);
        body_->addSubview(support_);
        body_->addSubview(field_);
        const auto glass = Mark::create("magnifyingglass", 20);
        glass->setFrame({kEdge - 2, kFieldY + 12, 24, 24});
        body_->addSubview(glass);

        const double y = kFieldY + (kFieldHeight - kWord) / 2, end = kWidth - kEdge + 10;
        const auto put = [&](double fromEnd, const std::shared_ptr<QuietButton> &button) {
            button->setFrame({end - kWord * (fromEnd + 1), y, kWord, kWord});
            body_->addSubview(button);
            return button;
        };
        system_ = {
            put(2, QuietButton::icon("gearshape", 20, [this] { handOff(context_.actions.openSettings); })),
            put(1, QuietButton::icon("lock", 20, [this] {
                close();
                if (auto *system = context_.services.system) system->lockScreen();
            })),
            put(0, QuietButton::icon("power", 20, [this] {
                handOff([toggle = context_.actions.togglePanel] {
                    if (toggle) toggle(PanelId::SessionMenu);
                });
            })),
        };
        clear_ = put(0, QuietButton::icon("xmark", 18, [this] { clearSearch(); }));

        wordsView_ = std::make_shared<View>();
        body_->addSubview(wordsView_);
        anchor_ = std::make_shared<View>();
        anchor_->setUserInteractionEnabled(false);
        body_->addSubview(anchor_);
        menu_ = std::make_shared<MoreMenu>(menuEnd_);
        anchor_->addInteraction(menu_);
        menuEnd_->onEnd = [this] {
            // The menu took the keyboard; the field gets it back when the menu let go
            surface_->post([this] {
                if (visible()) focusField();
            });
        };
    }

    void focusField() {
        field_->becomeFirstResponder();
        surface_->host().textInputStateDidChange();
        support_->setNeedsLayout();
    }

    bool updateTask() {
        const auto *agent = context_.services.agent;
        auto active = agent ? runningTask(agent->tasks()) : std::nullopt;
        if (active == task_) return false;
        task_ = std::move(active);
        return true;
    }

    // ---- What is on it ----

    double height() const { return surface_ ? surface_->config().size.height : kHeight; }

    void layout() {
        const double h = height();
        glass_->setFrame({0, 0, kWidth, h});
        body_->setBounds({0, 0, kWidth, h});
        const bool typed = !field_->displayText().empty();
        const ipr::Rect field{kEdge, kFieldY, (typed ? kWidth - kEdge + 10 - kWord - 8 : kWidth - kEdge + 10 - 3 * kWord - 8) - kEdge, kFieldHeight};
        field_->setFrame(field);
        support_->setFrame(field);
        support_->setNeedsLayout();
        clear_->setHidden(!typed);
        for (const auto &button : system_) button->setHidden(typed);
        page_->grid->setFrame({0, kPageY, kWidth, h - kPageY - kEdge - (words_.empty() ? 0 : wordsView_->bounds().size.height + 8)});
        // The page passes below the field in the 16 above its first line
        surface_->host().contentWindow()->rootViewController()->setAdditionalSafeAreaInsets({kPageY + kPageInset, 0, 0, 0});
        const double below = std::min(kPageY + kPageInset + page_->contentHeight() + 8, h - kEdge - wordsView_->bounds().size.height);
        wordsView_->setFrame({0, below, kWidth, wordsView_->bounds().size.height});
    }

    // What the chosen app can do besides opening, as words below what was found
    void showWords(const std::string &id) {
        if (wordsOf_ == id) return;
        wordsOf_ = id;
        word_.reset();
        for (const auto &word : words_) word.button->removeFromSuperview();
        words_.clear();
        const auto *apps = context_.services.apps;
        const auto *app = apps && !id.empty() ? apps->byId(id) : nullptr;
        double x = kName - 12, y = 0;
        const auto add = [&](const std::string &title, std::function<void()> action) {
            auto ink = Ink::create(14, 20, kPoint, 1, TextAlignment::Center);
            ink->set(title);
            const double width = std::min(kWidth - kEdge - kName + 24, std::ceil(ink->width() / 2) * 2 + 24);
            if (x > kName && x + width > kWidth - kEdge + 12) x = kName - 12, y += kWord;
            const auto button = QuietButton::create(std::move(ink), 12, action);
            button->setFrame({x, y, width, kWord});
            wordsView_->addSubview(button);
            words_.push_back({button, std::move(action)});
            x += width + 4;
        };
        if (app) {
            add("작은 창으로 열기", [this, id] { launch(id, os_services::LaunchMode::Floating); });
            for (const auto &action : app->actions)
                add(action.name, [this, id, key = action.id] { launch(id, os_services::LaunchMode::Default, key); });
        }
        wordsView_->setBounds({0, 0, kWidth, words_.empty() ? 0 : y + kWord});
        layout();
    }

    void chosen(size_t index) {
        focusWord({});
        const bool app = index < page_->items.size() && page_->items[index].isApp();
        showWords(searching_ && app ? page_->items[index].entry.id : std::string());
    }

    void focusWord(std::optional<size_t> word) {
        if (word_ == word) return;
        word_ = word;
        for (size_t i = 0; i < words_.size(); ++i) words_[i].button->setFocused(word_ == i);
        page_->setElsewhere(word_.has_value());
    }

    // `keep` what was chosen when it is still there. `again` when the apps themselves changed.
    void reload(bool keep, bool again) {
        const auto *apps = context_.services.apps;
        const auto was = page_->chosen && *page_->chosen < page_->items.size() ? page_->items[*page_->chosen].key : std::string();
        const double offset = page_->grid->contentOffset().y;
        query_ = field_->displayText();
        const bool searching = !trimmed(query_).empty();
        const bool turned = searching != searching_;
        if (turned) picked_ = false;
        searching_ = searching;
        focusWord({});
        page_->load(searching ? search(query_, apps) : browse(apps, task_), again || turned);
        layout();
        const auto stays = keep || picked_ ? page_->find(was) : std::nullopt;
        if (!stays) picked_ = false;
        if (keep && !turned) page_->grid->setContentOffset({0, std::clamp(offset, page_->grid->minimumContentOffset().y, std::max(page_->grid->minimumContentOffset().y, page_->grid->maximumContentOffset().y))});
        else page_->scrollToTop();
        page_->choose(stays ? stays : start(), AppPage::By::Program);
    }

    // What Return opens before anything is chosen
    std::optional<size_t> start() const {
        for (size_t i = 0; i < page_->items.size(); ++i)
            if (page_->items[i].isApp() || page_->items[i].section == Section::Agent) return i;
        return {};
    }

    void goTo(Section section, AppPage::By by) {
        const auto index = page_->first(section);
        if (!index) return;
        page_->scrollTo(section);
        page_->choose(index, by);
    }

    void clearSearch() {
        field_->setText("");
        focusField();
        reload(false, false);
    }

    // ---- Coming and going ----

    void open(bool all) {
        if (!surface_) initialize();
        if (visible()) {
            if (searching_ || !field_->displayText().empty()) clearSearch();
            if (all) goTo(Section::All, AppPage::By::Program);
            else {
                page_->scrollToTop();
                page_->choose(start(), AppPage::By::Program);
            }
            return;
        }
        ++generation_;
        deadline_.stop();
        surface_->setConfig(placement());
        page_->reset();
        for (const auto &button : system_) button->settle();
        clear_->settle();
        field_->setText("");
        updateTask();
        visible_ = true;
        reload(false, true);
        if (all) goTo(Section::All, AppPage::By::Program);
        const double away = surface_->config().anchors & wayland::AnchorBottom ? kRise : -kRise;
        if (!surface_->host().isShown())
            View::performWithoutAnimation([&] {
                glass_->setAlpha(0);
                body_->setTransform(ipr::Transform3D::translation(0, away));
            });
        surface_->present();
        focusField();
        ease(kEnter, true, [&] {
            glass_->setAlpha(1);
            body_->setTransform(ipr::Transform3D::identity);
        });
    }

    void close() {
        if (!visible()) return;
        visible_ = false;
        menu_->dismissMenu();
        // The keyboard and the pointer go at once, while the glass fades
        auto &host = surface_->host();
        if (const auto responder = host.contentWindow()->firstResponder()) responder->resignFirstResponder();
        auto config = surface_->config();
        config.keyboard = wayland::KeyboardInteractivity::None;
        host.surface().setLayerConfig(config);
        host.surface().setInputRegion(std::vector<wayland::Rect>{});
        const unsigned generation = ++generation_;
        deadline_.start(std::chrono::milliseconds(400)); // a sleeping screen sends no frames
        const double away = surface_->config().anchors & wayland::AnchorBottom ? kRise : -kRise;
        View::animate(
            kLeave, 0, {AnimationCurve::EaseOut, 1, false, false, false, true},
            [&] {
                glass_->setAlpha(0);
                body_->setTransform(ipr::Transform3D::translation(0, away));
            },
            // Runs inside a frame, which is no time to take its surface away
            [this, generation, alive = std::weak_ptr(alive_)](bool) {
                if (const auto living = alive.lock(); !living || !*living) return;
                surface_->post([this, generation] {
                    if (generation == generation_) hideNow();
                });
            }
        );
    }

    void hideNow() {
        deadline_.stop();
        if (surface_ && !visible_) surface_->hideNow();
    }

    void handOff(std::function<void()> next) {
        if (!visible()) return;
        // Off the screen before another panel takes the keyboard and the glass, and outside of this event
        close();
        surface_->post([this, next = std::move(next)] {
            if (visible()) return;
            ++generation_;
            hideNow();
            if (next) next();
        });
    }

    // ---- What it does ----

    void ask() {
        handOff([open = context_.actions.openQuickAgent, prompt = std::string(trimmed(field_->displayText()))] {
            if (open) open(prompt);
        });
    }

    void launch(const std::string &id, os_services::LaunchMode mode = os_services::LaunchMode::Default, const std::string &action = {}) {
        auto *apps = context_.services.apps;
        const auto *app = apps ? apps->byId(id) : nullptr;
        if (!visible() || !app) return;
        close();
        if (action.empty()) apps->launch(*app, mode);
        else apps->launchAction(*app, action);
    }

    void activate(size_t index) {
        if (index >= page_->items.size()) return;
        const auto item = page_->items[index];
        if (item.section == Section::Agent) ask();
        else if (item.section == Section::Task)
            handOff([open = context_.actions.openAgentHub, id = item.entry.id] {
                if (open) open(id);
            });
        else if (item.isApp()) launch(item.entry.id);
    }

    void submit() {
        if (word_ && *word_ < words_.size()) {
            const auto action = words_[*word_].action;
            action();
        } else if (page_->chosen) {
            activate(*page_->chosen);
        }
    }

    void togglePin(const std::string &id) {
        auto *apps = context_.services.apps;
        if (!apps || !apps->byId(id)) return;
        if (const auto pin = pinOf(*apps, id)) apps->unpin(*pin);
        else apps->pin(id);
        // After the menu is through with the row it came from
        surface_->post([this] {
            if (visible()) reload(true, true);
        });
    }

    void openMenu(size_t index) {
        const auto *apps = context_.services.apps;
        if (!apps || index >= page_->items.size() || !page_->items[index].isApp()) return;
        const auto id = page_->items[index].entry.id;
        const auto *app = apps->byId(id);
        if (!app) return;
        const bool pinned = pinOf(*apps, id).has_value();
        std::vector<std::shared_ptr<MenuElement>> actions{
            Action::create(pinned ? "고정 해제" : "고정", symbol(pinned ? "pin.slash" : "pin", 16), "pin", [this, id](Action &) { togglePin(id); }),
            Action::create("작은 창으로 열기", symbol("macwindow", 16), "floating", [this, id](Action &) { launch(id, os_services::LaunchMode::Floating); }),
        };
        for (const auto &action : app->actions)
            actions.push_back(Action::create(action.name, nullptr, action.id, [this, id, key = action.id](Action &) {
                launch(id, os_services::LaunchMode::Default, key);
            }));
        // Below the button, or below a tile's icon
        const auto frame = page_->rect(index);
        const bool tile = page_->items[index].section == Section::Pinned;
        const double x = tile ? frame.origin.x + kHit : frame.origin.x + frame.size.width - 8;
        const double y = kPageY + frame.origin.y - page_->grid->contentOffset().y + (tile ? 44 : kRow - 4);
        anchor_->setFrame({x, y, 1, 1});
        menu_->open(ContextMenuConfiguration::create(id, [actions = std::move(actions)](const auto &) { return Menu::create(actions); }));
    }

    bool key(const wayland::KeyInput &event) {
        if (!visible() || !event.pressed) return false;
        const auto code = event.keysym;
        if (menu_->presentedMenuView()) return false; // it has the keyboard
        surface_->post([this] { support_->setNeedsLayout(); }); // the caret may scroll the text
        const bool shift = event.modifiers & wayland::ModifierShift;
        if (code == XKB_KEY_Menu || (code == XKB_KEY_F10 && shift)) {
            if (page_->chosen && !word_) openMenu(*page_->chosen);
            return true;
        }
        if (event.modifiers & (wayland::ModifierAlt | wayland::ModifierLogo | wayland::ModifierControl)) return false;
        if (code == XKB_KEY_Return || code == XKB_KEY_KP_Enter) {
            if (!shift) return false;
            ask();
            return true;
        }
        if (code == XKB_KEY_slash && field_->displayText().empty()) {
            focusField();
            return true;
        }
        if (code == XKB_KEY_Tab || code == XKB_KEY_ISO_Left_Tab) {
            tab(shift || code == XKB_KEY_ISO_Left_Tab);
            return true;
        }
        const bool up = code == XKB_KEY_Up || code == XKB_KEY_KP_Up, down = code == XKB_KEY_Down || code == XKB_KEY_KP_Down;
        const bool left = code == XKB_KEY_Left || code == XKB_KEY_KP_Left, right = code == XKB_KEY_Right || code == XKB_KEY_KP_Right;
        if (!up && !down && !left && !right) return false;
        if (word_ && (left || right)) {
            focusWord(left ? (*word_ > 0 ? *word_ - 1 : 0) : std::min(*word_ + 1, words_.size() - 1));
            return true;
        }
        if ((left || right) && !field_->displayText().empty()) return false;
        move(up ? Direction::Up : down ? Direction::Down : left ? Direction::Left : Direction::Right);
        return true;
    }

    void move(Direction direction) {
        const size_t count = page_->items.size();
        if (!page_->chosen || !count) return;
        auto next = page_->step(*page_->chosen, direction);
        if (searching_) {
            // Around, and past the sentence that nothing was found
            if (!next) next = direction == Direction::Up ? count - 1 : 0;
            if (page_->items[*next].section == Section::Found && !page_->items[*next].isApp()) next = count - 1;
            picked_ = true;
        }
        if (next) page_->choose(next, AppPage::By::Keyboard);
    }

    // Between the pinned apps and all of them; while searching between what was found, its actions and the agent
    void tab(bool back) {
        const auto keyboard = AppPage::By::Keyboard;
        if (!searching_) {
            const bool inAll = page_->chosen && page_->items[*page_->chosen].section == Section::All;
            goTo(inAll ? Section::Pinned : Section::All, keyboard);
            return;
        }
        const auto agent = page_->first(Section::Agent);
        const bool atAgent = page_->chosen == agent && !word_;
        if (atAgent) {
            page_->choose(start(), keyboard);
            if (back && !words_.empty()) focusWord(0);
        } else if (!word_ != back && !words_.empty() && !(back && !word_)) {
            focusWord(0);
        } else if (back && word_) {
            page_->choose(page_->chosen, keyboard);
        } else {
            page_->choose(agent, keyboard);
        }
    }
};

StartMenuPanel::StartMenuPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
StartMenuPanel::~StartMenuPanel() = default;

void StartMenuPanel::open(bool allApps) {
    if (impl_) impl_->open(allApps);
}

void StartMenuPanel::toggle(bool allApps) {
    if (isVisible() && !allApps) close();
    else open(allApps);
}

void StartMenuPanel::close() {
    if (impl_) impl_->close();
}

void StartMenuPanel::toggle() { toggle(false); }

void StartMenuPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->light_ = lightMode;
    if (impl_->surface_) impl_->surface_->setAppearance(lightMode);
}

void StartMenuPanel::setVisible(bool visible) {
    if (visible) open();
    else close();
}

bool StartMenuPanel::isVisible() const { return impl_ && impl_->visible(); }

void StartMenuPanel::shutdown() { impl_.reset(); }

uiui::LinuxHost *StartMenuPanel::host() const {
    return impl_ && impl_->surface_ ? &impl_->surface_->host() : nullptr;
}

} // namespace os_shell
