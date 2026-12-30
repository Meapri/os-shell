#include "menu_popup.hpp"

#include "UiUi/Animation/Spring.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Text/StringLayout/StringLayout.h"
#include "UiUi/Views/ScrollView/ScrollEdgeEffect.h"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <array>
#include <cmath>
#include <utility>

namespace os_shell::bar {
using namespace uiui;
using os_services::MenuItem;

namespace dock {
namespace {
constexpr int kHaloPad = 2; // pixels around the glyphs: one that is filled and one that stays clear

// The coverage of an image's own pixels, one pixel wider all around
class HaloSource final : public ipr::ImageSource {
    public:
    HaloSource(const std::vector<uint8_t> &pixels, size_t width, size_t height, ipr::Size size)
        : columns_(width + 2 * kHaloPad), rows_(height + 2 * kHaloPad), alpha_(columns_ * rows_),
          size_{size.width + 2 * kHaloPad, size.height + 2 * kHaloPad} {
        const auto at = [&](long x, long y) {
            return x < 0 || y < 0 || x >= long(width) || y >= long(height) ? 0 : int(pixels[(size_t(y) * width + size_t(x)) * 4 + 3]);
        };
        for (size_t row = 0; row < rows_; ++row) {
            for (size_t column = 0; column < columns_; ++column) {
                const long x = long(column) - kHaloPad, y = long(row) - kHaloPad;
                const int straight = std::max({at(x, y), at(x - 1, y), at(x + 1, y), at(x, y - 1), at(x, y + 1)});
                const int across = std::max({at(x - 1, y - 1), at(x + 1, y - 1), at(x - 1, y + 1), at(x + 1, y + 1)});
                alpha_[row * columns_ + column] = uint8_t(std::max(straight, across * 6 / 10));
            }
        }
    }
    ipr::Size pixelSize() const override { return size_; }
    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        pixels.assign(width * height * 4, 0);
        for (size_t y = 0; y < std::min(height, rows_); ++y) {
            for (size_t x = 0; x < std::min(width, columns_); ++x) {
                std::fill_n(&pixels[(y * width + x) * 4], 4, alpha_[y * columns_ + x]);
            }
        }
        return true;
    }

    private:
    size_t columns_, rows_;
    std::vector<uint8_t> alpha_;
    ipr::Size size_;
};

std::shared_ptr<const Image> haloOf(const Image &image) {
    const auto size = image.pixelSize();
    const auto width = size_t(std::ceil(size.width - 1e-6)), height = size_t(std::ceil(size.height - 1e-6));
    std::vector<uint8_t> pixels;
    if (!width || !height || !image.source() || !image.source()->rasterize(width, height, size, pixels) ||
        pixels.size() < width * height * 4) {
        return {};
    }
    return Image::fromSource(std::make_shared<HaloSource>(pixels, width, height, size), image.scale())
        ->withRenderingMode(ImageRenderingMode::AlwaysTemplate);
}

std::shared_ptr<ImageView> still(const Color &tint) {
    auto view = std::make_shared<ImageView>();
    view->setContentGravity(ipr::ContentGravity::Center);
    view->setUserInteractionEnabled(false);
    view->setTintColor(tint);
    return view;
}
} // namespace

Color tone(unsigned dark, unsigned light, float alpha) {
    return Color::dynamic([=](const TraitCollection &traits) {
        const unsigned rgb = traits.userInterfaceStyle == UserInterfaceStyle::Dark ? dark : light;
        return Color(float(rgb >> 16 & 255) / 255, float(rgb >> 8 & 255) / 255, float(rgb & 255) / 255, alpha);
    });
}

const Color &ink() {
    static const auto value = tone(0xFFF9F1, 0x201B18);
    return value;
}
const Color &sub() {
    static const auto value = tone(0xE9DBCD, 0x483C35);
    return value;
}
const Color &point() {
    static const auto value = tone(0xFFC297, 0x8D3C1C);
    return value;
}
const Color &danger() {
    static const auto value = tone(0xFFBDBB, 0x942E39);
    return value;
}
const Color &support() {
    static const auto value = tone(0x413933, 0xE6DCCD);
    return value;
}
// One object per wash, or setting what is already there would cost a redraw
const Color &inkWash(float alpha) {
    static std::map<float, Color> made;
    return made.try_emplace(alpha, tone(0xFFF9F1, 0x201B18, alpha)).first->second;
}
const Color &pointWash(float alpha) {
    static std::map<float, Color> made;
    return made.try_emplace(alpha, tone(0xFFC297, 0x8D3C1C, alpha)).first->second;
}

std::shared_ptr<VisualEffectView> crystal(double radius, GlassEffectStyle style) {
    auto glass = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(style));
    glass->setContinuousCornerRadius(radius);
    return glass;
}

std::shared_ptr<View> plate(const Color &fill, double radius) {
    auto view = std::make_shared<View>();
    view->setBackgroundColor(fill);
    view->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    view->layer()->setCornerRadius(radius);
    view->setUserInteractionEnabled(false);
    return view;
}

Font face(double points, FontWeight weight) {
    const char *name = weight == FontWeight::Semibold ? "Pretendard-SemiBold" : "Pretendard-Medium";
    return Font::named(name, points).value_or(Font::systemFont(points, weight));
}

std::shared_ptr<Glyph> Glyph::create(std::shared_ptr<const Image> image, const Color &color) {
    auto view = std::make_shared<Glyph>();
    view->setUserInteractionEnabled(false);
    view->halo_ = still(support());
    view->image_ = still(color);
    view->addSubview(view->halo_);
    view->addSubview(view->image_);
    view->setImage(std::move(image));
    return view;
}

void Glyph::setImage(std::shared_ptr<const Image> image) {
    if (image_->image() == image) return;
    // A picture in its own colors has edges of its own
    halo_->setImage(image && image->rendersAsTemplate() ? haloOf(*image) : nullptr);
    image_->setImage(std::move(image));
    setNeedsLayout();
}

void Glyph::setColor(const Color &color) {
    if (image_->tintColor() != color) image_->setTintColor(color);
}

void Glyph::layoutSubviews() {
    View::layoutSubviews();
    const auto image = image_->image();
    if (!image) return;
    const auto size = image->size(), room = bounds().size;
    const double pad = kHaloPad / image->scale();
    const double x = ui::snap((room.width - size.width) / 2), y = ui::snap((room.height - size.height) / 2);
    View::performWithoutAnimation([&] {
        image_->setFrame({x, y, size.width, size.height});
        halo_->setFrame({x - pad, y - pad, size.width + 2 * pad, size.height + 2 * pad});
    });
}

void Glyph::traitCollectionDidChange(const TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    if (previous.displayScale != traitCollection().displayScale) setNeedsLayout();
}

std::shared_ptr<Word> Word::create(double points, FontWeight weight, const Color &color, TextAlignment alignment, bool steady) {
    auto view = std::make_shared<Word>();
    view->setUserInteractionEnabled(false);
    view->points_ = points;
    view->weight_ = weight;
    view->steady_ = steady;
    view->halo_ = still(support());
    view->label_ = std::make_shared<Label>();
    view->label_->setFont(face(points, weight));
    view->label_->setTextColor(color);
    view->label_->setTextAlignment(alignment);
    view->label_->setUserInteractionEnabled(false);
    view->addSubview(view->halo_);
    view->addSubview(view->label_);
    return view;
}

void Word::setText(const std::string &text) {
    if (std::exchange(text_, text) != text) compose();
}

void Word::setWeight(FontWeight weight) {
    if (std::exchange(weight_, weight) == weight) return;
    label_->setFont(face(points_, weight));
    compose();
}

void Word::setAlignment(TextAlignment alignment) {
    if (label_->textAlignment() == alignment) return;
    label_->setTextAlignment(alignment);
    stale_ = true;
    setNeedsLayout();
}

void Word::setColor(const Color &color) {
    if (label_->textColor() == color) return;
    label_->setTextColor(color);
}

void Word::compose() {
    stale_ = true;
    setNeedsLayout();
    if (!steady_) return label_->setText(text_);
    // The space a digit leaves in its cell goes half before and half behind it, as kerning of its neighbor and itself
    Label probe;
    probe.setFont(label_->font());
    std::array<double, 10> advance{};
    for (size_t digit = 0; digit < advance.size(); ++digit) {
        // Four times, or rounding to pixels would hide the difference
        probe.setText(std::string(4, char('0' + digit)));
        advance[digit] = probe.intrinsicContentSize().width / 4;
    }
    const double cell = std::ranges::max(advance);
    const auto rest = [&](char c) { return c >= '0' && c <= '9' ? (cell - advance[size_t(c - '0')]) / 2 : 0; };
    AttributedString string;
    for (size_t from = 0; from < text_.size();) {
        size_t to = from + 1;
        while (to < text_.size() && (text_[to] & 0xC0) == 0x80) ++to;
        TextAttributes attributes;
        attributes.kern = rest(text_[from]) + (to < text_.size() ? rest(text_[to]) : 0);
        string.append(std::string_view(text_).substr(from, to - from), attributes);
        from = to;
    }
    label_->setAttributedText(std::move(string));
}

double Word::width() const {
    return text_.empty() ? 0 : ui::snapUp(label_->intrinsicContentSize().width);
}

void Word::layoutSubviews() {
    View::layoutSubviews();
    const auto size = bounds().size;
    if (!stale_ && size == drawn_) return;
    stale_ = false;
    drawn_ = size;
    const double scale = ui::displayScale(), pad = kHaloPad / scale;
    std::shared_ptr<const Image> halo;
    if (!text_.empty() && size.width > 0 && size.height > 0) {
        // The very layout Label draws, at the place where it draws it
        TextAttributes defaults;
        defaults.font = label_->font();
        defaults.foregroundColor = Color::black();
        ParagraphStyle paragraph;
        paragraph.alignment = label_->textAlignment();
        paragraph.lineBreakMode = label_->lineBreakMode();
        defaults.paragraphStyle = paragraph;
        typeset::LayoutConstraints constraints;
        constraints.size = {std::max(1., size.width), std::max(1., size.height)};
        constraints.maximumNumberOfLines = 1;
        const auto layout = StringLayout::create(label_->attributedText().value_or(AttributedString(text_)), traitCollection(), constraints, defaults);
        if (layout && !layout->lines().empty()) {
            const double height = std::ceil(layout->size().height * scale) / scale;
            const double top = std::floor((size.height - height) / 2 * scale + .5) / scale;
            const double baseline = layout->lines().front().baseline.y;
            const auto text = layout->image(size, scale, {0, top + std::round(baseline * scale) / scale - baseline});
            if (text) halo = haloOf(*text);
        }
    }
    View::performWithoutAnimation([&] {
        label_->setFrame({0, 0, size.width, size.height});
        halo_->setFrame({-pad, -pad, size.width + 2 * pad, size.height + 2 * pad});
        halo_->setImage(std::move(halo));
    });
}

void Word::traitCollectionDidChange(const TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    if (previous.displayScale != traitCollection().displayScale) {
        stale_ = true;
        setNeedsLayout();
    }
}

std::shared_ptr<ActionButton> ActionButton::create() {
    auto button = std::make_shared<ActionButton>();
    button->setRequiredButtonMask(EventButtonMask::Primary | EventButtonMask::Secondary | EventButtonMask(4));
    // The pointer interaction tells what is hovered. An effect of its own would move the content along with the pointer.
    button->setPointerStyleProvider([](Button &, const auto &, const auto &) { return std::optional<PointerStyle>(); });
    button->color_ = inkWash(0);
    button->fill_ = plate(button->color_, 0);
    button->content_ = std::make_shared<View>();
    button->content_->setUserInteractionEnabled(false);
    button->addSubview(button->fill_);
    button->addSubview(button->content_);
    return button;
}

void ActionButton::seat(ipr::Rect frame, double radius) const {
    fill_->setFrame(frame);
    fill_->layer()->setCornerRadius(radius);
}

void ActionButton::paint(const Color &fill, double seconds) {
    if (color_ == fill) return;
    color_ = fill;
    if (seconds <= 0) return fill_->setBackgroundColor(fill);
    View::animate(seconds, 0, AnimationOptions(AnimationCurve::EaseOut), [this] { fill_->setBackgroundColor(color_); });
}

void ActionButton::pointerInteractionWillEnterRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &,
                                                      PointerInteractionAnimator &) {
    if (onHover) onHover(true);
}

void ActionButton::pointerInteractionWillExitRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &,
                                                     PointerInteractionAnimator &) {
    if (onHover) onHover(false);
}

void ActionButton::touchesBegan(const Touches &touches, const Event &event) {
    mouseButton = ui::buttonOf(event);
    Button::touchesBegan(touches, event);
}

bool ActionButton::pointMostlyInside(ipr::Point point, const Event *event) const {
    const auto size = bounds().size;
    // The root projects an edge press into the button. Its release still has the actual pointer location.
    return (point.x >= -reach.left && point.y >= -reach.top && point.x < size.width + reach.right &&
            point.y < size.height + reach.bottom) || Button::pointMostlyInside(point, event);
}

void ActionButton::layoutSubviews() {
    Button::layoutSubviews();
    const auto size = bounds().size;
    if (content_->bounds().size != size) {
        content_->setBounds({0, 0, size.width, size.height});
        content_->setCenter({size.width / 2, size.height / 2});
    }
}

void ActionButton::stateDidChange() {
    Button::stateDidChange();
    const bool now = isHighlighted();
    if (!content_ || std::exchange(down_, now) == now) return;
    if (now) {
        View::performWithoutAnimation([this] { content_->setTransform(ipr::Transform3D::scale(.975, .975)); });
    } else {
        static const double back = Spring::fromSettlingDuration(.16, 1).duration();
        View::animateSpring(back, 0, 0, 0, {}, [this] { content_->setTransform(ipr::Transform3D::identity); });
    }
    if (onPress) onPress(now);
}
} // namespace dock

namespace {
constexpr double kInset = 8, kLead = 16, kTextLead = 44, kPicture = 20, kRadius = 20;
constexpr double kMinWidth = 224, kMaxWidth = 328;
constexpr double kRise = .14, kFall = .11, kTravel = 4;
constexpr double kMoreGap = 4; // popupOrigin keeps 8 to its anchor, a panel at the bar 12

// The one source of a row's height: what is drawn, hit and scrolled
double pitch(const MenuRow &row) {
    return menuRowHeight(row) + 4;
}

MenuItem *findItem(MenuItem &item, int id) {
    if (item.id == id) return &item;
    for (auto &child : item.children) {
        if (auto *found = findItem(child, id)) return found;
    }
    return nullptr;
}

bool containsPoint(RectD frame, PointD p) {
    return p.x >= frame.x && p.x < frame.right() && p.y >= frame.y && p.y < frame.bottom();
}

ipr::Transform3D towards(BarEdge edge, double way) {
    auto moved = ipr::Transform3D::identity;
    const bool rail = edge == BarEdge::Left || edge == BarEdge::Right;
    (rail ? moved.m41 : moved.m42) = edge == BarEdge::Bottom || edge == BarEdge::Right ? way : -way;
    return moved;
}
} // namespace

MenuPopup::MenuPopup(ShellContext &context)
    : context_(context), later_(context.app.loop()), overlay_(context, "os-tray-menu") {
    overlay_.onWillHide = [this] {
        notifyClosed();
        clearContent();
    };
}

void MenuPopup::build() {
    if (card_) return;
    holder_ = std::make_shared<View>();
    card_ = dock::crystal(kRadius, GlassEffectStyle::Regular);
    overlay_.setGlassProfile(card_, wayland::GlassProfile::Regular);
    overlay_.root()->addSubview(holder_);
    holder_->addSubview(card_);
    overlay_.root()->onBackgroundTap = [this](ui::Button, PointD point) {
        if (!containsPoint(frame_, point)) {
            later_.run([this] { close(); });
        }
    };
    overlay_.setKeyHandler([this](const auto &event) { return key(event); });
}

void MenuPopup::clearContent() {
    ++revision_;
    if (content_) content_->removeFromSuperview();
    content_.reset();
    list_.reset();
    ring_.reset();
    rows_.clear();
    boxes_.clear();
    buttons_.clear();
    selected_ = -1;
}

void MenuPopup::open(Request request) {
    if (isOpen()) notifyClosed();
    build();
    request_ = std::move(request);
    path_.clear();
    View::performWithoutAnimation([&] {
        rebuild();
        holder_->setAlpha(.02);
        content_->setTransform(towards(request_.edge, kTravel));
    });
    overlay_.open(request_.output, kRise, [this] {
        holder_->setAlpha(1);
        if (content_) content_->setTransform(ipr::Transform3D::identity);
    });
}

void MenuPopup::update(MenuItem root) {
    if (!isOpen()) return;
    request_.root = std::move(root);
    while (!menuLevel(request_.root, path_)) path_.pop_back();
    rebuild(true);
}

void MenuPopup::fill(int id, std::vector<MenuItem> children) {
    if (!isOpen()) return;
    if (auto *item = findItem(request_.root, id)) {
        item->children = std::move(children);
        if (!path_.empty() && path_.back() == id) rebuild(true);
    }
}

bool MenuPopup::destructive(const MenuRow &row) const {
    return path_.empty() && std::ranges::find(request_.closing, row.id) != request_.closing.end();
}

std::shared_ptr<const Image> MenuPopup::rowIcon(const MenuRow &row) const {
    if (row.kind == MenuRow::Kind::Back) return ui::symbol("chevron.left", 14);
    if (path_.empty()) {
        const auto known = request_.symbols.find(row.id);
        if (known != request_.symbols.end()) return ui::symbol(known->second, 16);
    }
    auto image = row.icon;
    if (!image && !row.iconName.empty() && context_.services.apps) {
        image = context_.services.apps->icons().load(row.iconName, int(std::lround(16 * ui::displayScale())));
    }
    return image ? ui::toGlyph(image, double(std::max(image->width, image->height)) / 16) : nullptr;
}

void MenuPopup::rebuild(bool preserve) {
    const auto *level = menuLevel(request_.root, path_);
    if (!level) return;
    const double scroll = preserve && list_ ? list_->contentOffset().y : 0;
    std::optional<int> selected;
    if (preserve && selected_ >= 0) selected = rows_[size_t(selected_)].id;
    clearContent();
    const auto revision = revision_;
    const bool nested = !path_.empty();
    rows_ = menuRows(*level, nested ? std::optional<std::string>(level->label) : std::nullopt);
    if (rows_.empty() || (nested && rows_.size() == 1)) {
        MenuRow empty;
        empty.label = "사용할 수 있는 항목이 없어요";
        empty.enabled = false;
        rows_.push_back(std::move(empty));
    }

    const bool titled = !nested && !request_.title.empty();
    std::vector<std::shared_ptr<const Image>> icons;
    bool pictured = titled && request_.image;
    double height = 0, widest = 0;
    const auto measure = dock::Word::create(14, FontWeight::Semibold);
    for (const auto &row : rows_) {
        const bool item = row.kind != MenuRow::Kind::Separator;
        icons.push_back(item ? rowIcon(row) : nullptr);
        pictured |= bool(icons.back());
        height += pitch(row);
        if (!item) continue;
        measure->setText(row.label);
        widest = std::max(widest, measure->width() + (row.submenu || row.checked ? 28 : 0));
    }
    const double lead = pictured ? kTextLead : kLead;
    const auto detail = titled && !request_.detail.empty()
                            ? dock::Word::create(13, FontWeight::Medium, dock::sub(), TextAlignment::Right) : nullptr;
    if (detail) detail->setText(request_.detail);
    if (titled) {
        measure->setText(request_.title);
        widest = std::max(widest, measure->width() + (detail ? detail->width() + 12 : 0));
    }

    const auto output = ui::sizeOf(ui::outputInfo(context_.app, request_.output));
    const bool rail = request_.edge == BarEdge::Left || request_.edge == BarEdge::Right;
    const double across = barDepth(rail) + 12 + 12;
    const double width = std::max(1., std::min(std::clamp(std::ceil(lead + widest + kLead), kMinWidth, kMaxWidth),
                                               output.width - (rail ? across : 24)));
    const double head = titled ? 36 : 0;
    const double viewport = std::max(1., std::min(height, output.height - (rail ? 24 : across) - head - 2 * kInset));
    const SizeD size{width, head + viewport + 2 * kInset};
    auto anchor = request_.anchor;
    (rail ? anchor.x : anchor.y) -= kMoreGap;
    (rail ? anchor.width : anchor.height) += 2 * kMoreGap;
    const auto at = popupOrigin(request_.edge, anchor, size, output);
    frame_ = {at.x, at.y, size.width, size.height};
    holder_->setFrame(ui::rect(frame_));
    card_->setFrame({0, 0, size.width, size.height});
    content_ = std::make_shared<View>();
    content_->setFrame({0, 0, size.width, size.height});
    card_->contentView()->addSubview(content_);

    if (titled) {
        if (request_.image) {
            const auto picture = std::make_shared<ImageView>(request_.image);
            picture->setContentGravity(ipr::ContentGravity::ResizeAspect);
            picture->setFrame({kLead, kInset + (head - kPicture) / 2, kPicture, kPicture});
            content_->addSubview(picture);
        }
        const double tail = detail ? detail->width() : 0;
        const auto title = dock::Word::create(14, FontWeight::Semibold, dock::ink(), TextAlignment::Left);
        title->setText(request_.title);
        title->setFrame({request_.image ? kTextLead : kLead, kInset,
                         width - (request_.image ? kTextLead : kLead) - kLead - (detail ? tail + 12 : 0), head});
        content_->addSubview(title);
        if (detail) {
            detail->setFrame({width - kLead - tail, kInset, tail, head});
            content_->addSubview(detail);
        }
    }

    const double inner = width - 2 * kInset;
    list_ = std::make_shared<ScrollView>();
    list_->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
    list_->setFrame({kInset, kInset + head, inner, viewport});
    list_->setContentSize({inner, height});
    list_->setBounces(false);
    list_->setDelaysContentTouches(false);
    list_->setScrollEnabled(height > viewport);
    list_->setShowsHorizontalScrollIndicator(false);
    list_->topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
    list_->topEdgeEffect().setHidden(height <= viewport);
    content_->addSubview(list_);

    double y = 0;
    int restore = -1;
    for (size_t index = 0; index < rows_.size(); ++index) {
        const auto &row = rows_[index];
        const RectD box{0, y, inner, pitch(row)};
        boxes_.push_back(box);
        buttons_.emplace_back();
        y += box.height;
        if (row.kind == MenuRow::Kind::Separator) {
            const auto line = dock::plate(dock::inkWash(.16f), 0);
            line->setFrame({lead - kInset, ui::snap(box.y + box.height / 2), width - lead - kLead, 1 / ui::displayScale()});
            list_->addSubview(line);
            continue;
        }
        const auto button = dock::ActionButton::create();
        buttons_.back() = button;
        button->setFrame(ui::rect(box));
        button->seat({0, 0, box.width, box.height}, kRadius - kInset);
        button->setUserInteractionEnabled(row.selectable());
        const auto &color = destructive(row) ? dock::danger() : row.selectable() ? dock::ink() : dock::sub();
        const bool strong = row.checked || row.kind == MenuRow::Kind::Back;
        if (icons[index]) {
            const auto picture = dock::Glyph::create(icons[index], color);
            picture->setFrame({kLead - kInset, (box.height - kPicture) / 2, kPicture, kPicture});
            button->add(picture);
        }
        const auto label = dock::Word::create(14, strong ? FontWeight::Semibold : FontWeight::Medium, color, TextAlignment::Left);
        const bool tail = row.submenu || row.checked;
        label->setText(row.label);
        label->setFrame({lead - kInset, 0, width - lead - kLead - (tail ? 28 : 0), box.height});
        button->add(label);
        if (tail) {
            const auto mark = dock::Glyph::create(ui::symbol(row.submenu ? "chevron.right" : "checkmark", row.submenu ? 12 : 14), color);
            mark->setFrame({inner - 24, (box.height - 16) / 2, 16, 16});
            button->add(mark);
        }
        button->onHover = [this, revision, index](bool inside) {
            if (revision != revision_ || !isOpen()) return;
            if (inside) select(int(index));
            else if (selected_ == int(index)) select(-1);
        };
        button->onPress = [this, revision, index](bool down) {
            if (revision != revision_ || index >= buttons_.size()) return;
            buttons_[index]->paint(dock::inkWash(down ? dock::kPress : selected_ == int(index) ? dock::kHover : 0));
        };
        button->setAction([this, revision, index](const auto &) {
            later_.run([this, revision, index] {
                if (revision == revision_) pick(index);
            });
        });
        list_->addSubview(button);
        if (selected == row.id && row.selectable()) restore = int(index);
    }
    // Where the keyboard is. The pointer needs none.
    ring_ = std::make_shared<ui::OutlineView>(kRadius - kInset, 2);
    ring_->setColor(dock::point());
    ring_->setHidden(true);
    list_->addSubview(ring_);
    if (scroll > 0) list_->setContentOffset({0, std::min(scroll, height - viewport)});
    if (restore >= 0) select(restore);
}

void MenuPopup::select(int index, bool keyboard) {
    if (!list_) return;
    ring_->setHidden(!keyboard || index < 0);
    if (index >= 0 && keyboard) {
        View::performWithoutAnimation([&] { ring_->setFrame(ui::rect(boxes_[size_t(index)])); });
        list_->scrollRectToVisible(ui::rect(boxes_[size_t(index)]));
    }
    if (selected_ == index) return;
    if (selected_ >= 0) buttons_[size_t(selected_)]->paint(dock::inkWash(0), keyboard ? 0 : .11);
    selected_ = index;
    if (index >= 0) buttons_[size_t(index)]->paint(dock::inkWash(dock::kHover), keyboard ? 0 : .08);
}

void MenuPopup::pick(size_t index) {
    if (!isOpen() || index >= rows_.size()) return;
    const auto &row = rows_[index];
    if (!row.selectable()) return;
    if (row.kind == MenuRow::Kind::Back) return goBack();
    const int id = row.id;
    if (row.submenu) {
        path_.push_back(id);
        rebuild();
        if (request_.onLevel) request_.onLevel(id);
    } else {
        close([pick = request_.onPick, id] {
            if (pick) pick(id);
        });
    }
}

void MenuPopup::goBack() {
    if (path_.empty() || !isOpen()) return;
    const int id = path_.back();
    path_.pop_back();
    rebuild();
    const auto item = std::ranges::find(rows_, id, &MenuRow::id);
    if (item != rows_.end() && item->selectable()) select(int(item - rows_.begin()), true);
}

void MenuPopup::notifyClosed() {
    if (auto closed = std::exchange(request_.onClosed, {})) closed();
}

void MenuPopup::close(std::function<void()> after) {
    if (!isOpen()) return;
    overlay_.close(kFall, [this] { holder_->setAlpha(0); }, std::move(after));
    notifyClosed();
}

void MenuPopup::closeNow() {
    overlay_.closeNow();
    notifyClosed();
}

bool MenuPopup::key(const wayland::KeyInput &event) {
    if (!event.pressed || !isOpen()) return true;
    switch (event.keysym) {
        case XKB_KEY_Escape:
            later_.run([this] { path_.empty() ? close() : goBack(); });
            break;
        case XKB_KEY_Home:
        case XKB_KEY_End:
            select(stepMenuRow(rows_, -1, event.keysym == XKB_KEY_Home ? 1 : -1), true);
            break;
        case XKB_KEY_Down:
        case XKB_KEY_Up:
            select(stepMenuRow(rows_, selected_, event.keysym == XKB_KEY_Down ? 1 : -1), true);
            break;
        case XKB_KEY_Left:
            later_.run([this] { goBack(); });
            break;
        case XKB_KEY_Right:
            if (selected_ < 0 || !rows_[size_t(selected_)].submenu) break;
            [[fallthrough]];
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:
        case XKB_KEY_space:
            if (selected_ >= 0) {
                later_.run([this, revision = revision_, index = size_t(selected_)] {
                    if (revision == revision_) pick(index);
                });
            }
            break;
        default: break;
    }
    return true;
}

} // namespace os_shell::bar
