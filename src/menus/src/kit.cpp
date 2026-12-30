#include "kit.hpp"

#include "model.hpp"

#include "UiUi/Gestures/TapGestureRecognizer/TapGestureRecognizer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace os_shell::menus {

using namespace uiui;

// ---- Colors ----

namespace {
template <typename Pick> Color adaptive(Pick pick) {
    return Color::dynamic([pick](const TraitCollection &traits) {
        return pick(traits.userInterfaceStyle != UserInterfaceStyle::Dark);
    });
}
} // namespace

// One object per color: views compare dynamic colors by identity.
namespace ink {
const Color &primary() { static const Color c = adaptive(&ShellPalette::inkPrimary); return c; }
// Stronger than the palette's, which wash out on dark glass over a white window and on light glass over a black
// one. src/agent and the overview have the same two.
const Color &secondary() {
    static const Color c = adaptive([](bool light) { return light ? ShellPalette::inkSecondary(true) : Color(0xec / 255.0f, 0xec / 255.0f, 0xef / 255.0f); });
    return c;
}
const Color &muted() {
    static const Color c = adaptive([](bool light) {
        return light ? Color(0x3f / 255.0f, 0x3f / 255.0f, 0x46 / 255.0f) : Color(0xd0 / 255.0f, 0xd0 / 255.0f, 0xd6 / 255.0f);
    });
    return c;
}
const Color &subtle() { static const Color c = adaptive(&ShellPalette::surfaceSubtle); return c; }
const Color &hover() { static const Color c = adaptive(&ShellPalette::surfaceHover); return c; }
const Color &pressed() {
    static const Color c = adaptive([](bool light) {
        return ShellPalette::surfaceHover(light).withAlphaComponent(light ? 0.16f : 0.22f);
    });
    return c;
}
const Color &hairline() { static const Color c = adaptive(&ShellPalette::hairline); return c; }
const Color &accent() { static const Color c = adaptive(&ShellPalette::accent); return c; }
const Color &accentHover() {
    static const Color c = adaptive([](bool light) { return ShellPalette::accent(light).withAlphaComponent(0.86f); });
    return c;
}
const Color &green() { static const Color c = adaptive(&ShellPalette::green); return c; }
const Color &amber() { static const Color c = adaptive(&ShellPalette::amber); return c; }
const Color &red() { static const Color c = adaptive(&ShellPalette::red); return c; }
const Color &white() { static const Color c = Color::white(); return c; }
const Color &clear() { static const Color c = Color::clear(); return c; }
} // namespace ink

// ---- Images ----

namespace {
// Premultiplied BGRA8 pixels, as IPR takes them
class PixelSource final : public ipr::ImageSource {
public:
    explicit PixelSource(const os_services::RgbaImage &image)
        : width_(size_t(image.width)), height_(size_t(image.height)), pixels_(width_ * height_ * 4) {
        for (size_t i = 0; i < pixels_.size(); i += 4) {
            const unsigned alpha = image.pixels[i + 3];
            const auto channel = [&](size_t offset) {
                const unsigned value = image.pixels[i + offset];
                return uint8_t(image.premultiplied ? value : (value * alpha + 127) / 255);
            };
            pixels_[i] = channel(2);
            pixels_[i + 1] = channel(1);
            pixels_[i + 2] = channel(0);
            pixels_[i + 3] = uint8_t(alpha);
        }
    }

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }

    // The renderer may ask for room around the image, never for another size
    bool rasterize(size_t width, size_t height, ipr::Size size, std::vector<uint8_t> &pixels) const override {
        if (size != pixelSize() || width < width_ || height < height_) return false;
        pixels.assign(width * height * 4, 0);
        for (size_t row = 0; row < height_; ++row)
            std::memcpy(pixels.data() + row * width * 4, pixels_.data() + row * width_ * 4, width_ * 4);
        return true;
    }

private:
    size_t width_, height_;
    std::vector<uint8_t> pixels_;
};
} // namespace

std::shared_ptr<const Image> imageFromRgba(const os_services::RgbaImage &image, double scale) {
    if (image.width <= 0 || image.height <= 0 || image.pixels.size() < size_t(image.width) * size_t(image.height) * 4)
        return nullptr;
    return Image::fromSource(std::make_shared<PixelSource>(image), scale);
}

std::shared_ptr<const Image> symbol(std::string_view name, double points, ImageSymbolWeight weight) {
    return Image::systemNamed(name, ImageSymbolConfiguration::withPointSize(points, weight));
}

std::shared_ptr<const Image> IconCache::app(const std::string &id, double points, double scale) {
    auto *apps = context_.services.apps;
    if (!apps || id.empty()) return nullptr;
    const int pixels = int(std::lround(points * scale));
    const Key key{id, pixels};
    if (const auto found = images_.find(key); found != images_.end()) {
        order_.splice(order_.begin(), order_, found->second.lru);
        return found->second.image;
    }
    const auto *app = apps->byId(id);
    const auto icon = app ? apps->icon(*app, pixels) : nullptr;
    auto image = icon ? imageFromRgba(*icon, scale) : nullptr;
    if (maxEntries_ == 0) return image;
    order_.push_front(key);
    images_.emplace(key, Entry{image, order_.begin()});
    while (images_.size() > maxEntries_) {
        images_.erase(order_.back());
        order_.pop_back();
    }
    return image;
}

void IconCache::pruneExcept(const std::unordered_set<std::string> &keepIds) {
    for (auto it = order_.begin(); it != order_.end();) {
        if (keepIds.contains(it->first)) {
            ++it;
        } else {
            images_.erase(*it);
            it = order_.erase(it);
        }
    }
}

// ---- Views ----

std::shared_ptr<Label> makeLabel(double points, FontWeight weight, const Color &color, TextAlignment alignment) {
    auto label = std::make_shared<Label>();
    label->setFont(Font::systemFont(points, weight));
    label->setTextColor(color);
    label->setTextAlignment(alignment);
    label->setUserInteractionEnabled(false);
    return label;
}

std::shared_ptr<View> makeFill(const Color &color, double radius) {
    auto view = std::make_shared<View>();
    view->setBackgroundColor(color);
    view->setUserInteractionEnabled(false);
    setCorner(*view, radius);
    return view;
}

std::shared_ptr<ImageView> makeSymbol(const Color &tint) {
    auto view = std::make_shared<ImageView>();
    view->setTintColor(tint);
    view->setContentGravity(ipr::ContentGravity::Center);
    view->setUserInteractionEnabled(false);
    return view;
}

std::shared_ptr<VisualEffectView> makeGlass(double radius, GlassEffectStyle style) {
    auto view = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(style));
    view->setContinuousCornerRadius(radius);
    // A neutral veil between the glass and what is written on it. Regular glass blurs what is behind it and
    // holds its luminance back by itself: a thin one is enough on dark glass, and light glass goes without, as
    // white would only wash it out. Clear glass does neither: it takes the veil src/core has. src/agent and
    // src/bar have the thin one, too.
    static const Color light = adaptive([](bool light) { return light ? Color(1, 1, 1, 0.00f) : Color(0.04f, 0.04f, 0.05f, 0.15f); });
    static const Color heavy = adaptive([](bool light) { return light ? Color(1, 1, 1, 0.10f) : Color(0.09f, 0.09f, 0.10f, 0.32f); });
    view->contentView()->setBackgroundColor(style == GlassEffectStyle::Regular ? light : heavy);
    setCorner(*view->contentView(), radius);
    return view;
}

std::shared_ptr<LinuxTextField> makeField(const std::string &placeholder, double points, double inset) {
    auto field = std::make_shared<LinuxTextField>();
    field->setFont(Font::systemFont(points));
    field->setTextColor(ink::primary());
    field->setTintColor(ink::accent());
    field->setPlaceholder(placeholder);
    field->setContentInsets({0, inset, 0, inset});
    // The field tints a template image with the vibrant secondary label color
    if (const auto glass = symbol("magnifyingglass", points))
        field->setLeadingImage(glass->withTintColor(ink::secondary()));
    // The placeholder has no color of its own to set, and its label is only there after a layout
    field->setNeedsLayout();
    field->layoutIfNeeded();
    const std::function<void(View &)> visit = [&](View &view) {
        for (const auto &child : view.allSubviews()) {
            const auto label = std::dynamic_pointer_cast<Label>(child);
            if (label && label->text() == placeholder) label->setTextColor(ink::muted());
            visit(*child);
        }
    };
    visit(*field);
    return field;
}

void setCorner(View &view, double radius) {
    view.layer()->setCornerRadius(radius);
    view.layer()->setCornerCurve(ipr::CornerCurve::Continuous);
}

void placeTop(Label &label, ipr::Rect frame) {
    frame.size.height = std::min(frame.size.height, std::ceil(label.sizeThatFits(frame.size).height));
    label.setFrame(frame);
}

void reveal(ScrollView &scroll, ipr::Rect rect) {
    const double height = scroll.bounds().size.height;
    const double limit = std::max(0.0, scroll.contentSize().height - height);
    double y = scroll.contentOffset().y;
    if (rect.origin.y < y) y = rect.origin.y;
    else if (rect.origin.y + rect.size.height > y + height) y = rect.origin.y + rect.size.height - height;
    y = std::clamp(y, 0.0, limit);
    if (y != scroll.contentOffset().y) scroll.setContentOffset({0, y});
}

bool HoverFilter::moved(ipr::Point point) {
    const bool moved = last_ && (std::abs(point.x - last_->x) > 0.5 || std::abs(point.y - last_->y) > 0.5);
    last_ = point;
    return moved;
}

// ---- IconView ----

std::shared_ptr<IconView> IconView::create() {
    auto view = std::make_shared<IconView>();
    view->setUserInteractionEnabled(false);
    view->image_ = std::make_shared<ImageView>();
    view->letter_ = makeLabel(13, FontWeight::Semibold, ink::secondary(), TextAlignment::Center);
    view->addSubview(view->image_);
    view->addSubview(view->letter_);
    return view;
}

void IconView::show(std::shared_ptr<const Image> image, const std::string &name) {
    isSymbol_ = false;
    const bool hasImage = image != nullptr;
    image_->setContentGravity(ipr::ContentGravity::ResizeAspect);
    image_->setImage(std::move(image));
    image_->setHidden(!hasImage);
    letter_->setHidden(hasImage);
    letter_->setText(hasImage ? "" : firstLetter(name));
    setBackgroundColor(hasImage ? ink::clear() : ink::hover());
    setNeedsLayout();
}

void IconView::showSymbol(std::string_view name, double points, const Color &tint, const Color &background) {
    isSymbol_ = true;
    image_->setContentGravity(ipr::ContentGravity::Center);
    image_->setTintColor(tint);
    image_->setImage(symbol(name, points, ImageSymbolWeight::Semibold));
    image_->setHidden(false);
    letter_->setHidden(true);
    setBackgroundColor(background);
    setNeedsLayout();
}

void IconView::layoutSubviews() {
    image_->setFrame(bounds());
    letter_->setFrame(bounds());
    letter_->setFont(Font::systemFont(std::round(bounds().size.width * 0.44), FontWeight::Semibold));
    setCorner(*this, bounds().size.width * 0.27);
}

// ---- Tile ----

namespace {
// See PanelSurface: UiUi takes the pointer for locked there
struct PanelHoverRecognizer final : HoverGestureRecognizer {
    bool wantsHoverEventsWhilePointerIsLocked() const override { return true; }
};
} // namespace

std::shared_ptr<Tile> Tile::create(double radius) { return create(radius, Colors{}); }

std::shared_ptr<Tile> Tile::create(double radius, Colors colors) {
    auto tile = std::make_shared<Tile>();
    tile->colors_ = std::move(colors);
    setCorner(*tile, radius);
    tile->setBackgroundColor(tile->colors_.rest);
    tile->hoverRecognizer_ = std::make_shared<PanelHoverRecognizer>();
    tile->hoverRecognizer_->addTarget(tile, &Tile::hoverChanged);
    tile->addGestureRecognizer(tile->hoverRecognizer_);
    auto secondary = std::make_shared<TapGestureRecognizer>();
    secondary->setButtonMaskRequired(EventButtonMask::Secondary);
    secondary->addTarget(tile, &Tile::secondaryClicked);
    tile->addGestureRecognizer(secondary);
    return tile;
}

std::shared_ptr<Tile> Tile::button(std::string_view symbolName, double points, double side) {
    auto tile = create(side / 2);
    tile->setSymbol(symbolName, points, ink::primary());
    return tile;
}

void Tile::setSymbol(std::string_view name, double points, const Color &tint) {
    if (!symbol_) {
        symbol_ = makeSymbol(tint);
        addSubview(symbol_);
    }
    symbol_->setTintColor(tint);
    symbol_->setImage(symbol(name, points));
    setNeedsLayout();
}

void Tile::setTitle(const std::string &text, double points, FontWeight weight, const Color &color) {
    if (!title_) {
        title_ = makeLabel(points, weight, color, TextAlignment::Center);
        addSubview(title_);
    }
    title_->setFont(Font::systemFont(points, weight));
    title_->setTextColor(color);
    title_->setText(text);
    setNeedsLayout();
}

double Tile::titleWidth() const {
    return title_ ? std::ceil(title_->sizeThatFits({1000, 100}).width) : 0;
}

void Tile::setColors(Colors colors) {
    colors_ = std::move(colors);
    update();
}

void Tile::setMarked(bool marked) {
    if (marked_ != marked) {
        marked_ = marked;
        update();
    }
}

void Tile::touchesEnded(const Touches &touches, const Event &event) {
    const auto self = shared_from_this();
    const bool clicked = isEnabled() && isTracking() && isTouchInside();
    Control::touchesEnded(touches, event);
    if (clicked && onClick) {
        const auto handler = onClick; // which may replace the tile's content
        handler(false);
    }
}

void Tile::secondaryClicked() {
    if (isEnabled() && onClick) {
        const auto handler = onClick;
        handler(true);
    }
}

void Tile::hoverChanged() {
    const auto state = hoverRecognizer_->state();
    const bool inside = state == GestureState::Began || state == GestureState::Changed;
    if (hovered_ != inside) {
        hovered_ = inside;
        update();
    }
    if (onHover) {
        std::optional<ipr::Point> point;
        if (inside) {
            const auto local = hoverRecognizer_->locationInView(shared_from_this());
            const auto root = std::static_pointer_cast<View>(window());
            point = local && root ? convertPointToView(*local, root) : std::nullopt;
            if (!point) return;
        }
        const auto handler = onHover;
        handler(point);
    }
}

void Tile::stateDidChange() {
    Control::stateDidChange();
    if (wasHighlighted_ != isHighlighted()) {
        wasHighlighted_ = isHighlighted();
        const double scale = wasHighlighted_ ? 0.965 : 1;
        View::animateSpring(wasHighlighted_ ? 0.18 : 0.32, wasHighlighted_ ? 0 : 0.3, 0, 0, {}, [&] {
            setTransform(ipr::Transform3D::scale(scale, scale));
        });
    }
    setAlpha(isEnabled() ? 1 : 0.42);
    update();
}

void Tile::layoutSubviews() {
    Control::layoutSubviews();
    if (symbol_) symbol_->setFrame(bounds());
    if (title_) title_->setFrame(bounds());
}

void Tile::update() {
    const Color &color = isHighlighted() ? colors_.pressed : hovered_ || marked_ ? colors_.hover : colors_.rest;
    if (!(backgroundColor() == color)) setBackgroundColor(color);
}

// ---- ResultRow ----

ResultRow::ResultRow(double width, double height)
    : width_(width), height_(height), tile_(Tile::create(12)), icon_(IconView::create()),
      title_(makeLabel(14, FontWeight::Medium, ink::primary())),
      detail_(makeLabel(12, FontWeight::Regular, ink::muted())),
      hint_(makeLabel(11.5, FontWeight::Medium, ink::muted(), TextAlignment::Right)) {
    for (const auto &view : std::initializer_list<std::shared_ptr<View>>{icon_, title_, detail_, hint_})
        tile_->addSubview(view);
    icon_->setFrame({10, (height - 28) / 2, 28, 28});
}

void ResultRow::setTexts(const std::string &title, const std::string &detail) {
    title_->setText(title);
    detail_->setText(detail);
    layout();
}

void ResultRow::setHint(const std::string &hint) {
    if (hint_->text() != hint) {
        hint_->setText(hint);
        layout();
    }
}

void ResultRow::layout() {
    const ipr::Size any{width_, height_};
    const double hint = hint_->text().empty() ? 0 : std::ceil(hint_->sizeThatFits(any).width);
    const double left = 50, right = width_ - 12 - (hint > 0 ? hint + 12 : 0);
    const bool hasDetail = !detail_->text().empty();
    const double title = std::min(std::ceil(title_->sizeThatFits(any).width), (right - left) * (hasDetail ? 0.68 : 1));
    title_->setFrame({left, 0, title, height_});
    detail_->setFrame({left + title + 10, 0.5, std::max(0.0, right - left - title - 10), height_});
    hint_->setFrame({width_ - 12 - hint, 0, hint, height_});
}

} // namespace os_shell::menus
