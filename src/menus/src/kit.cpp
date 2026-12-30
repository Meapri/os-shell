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
Color hex(uint32_t rgb, float alpha = 1) {
    return {float(rgb >> 16 & 0xff) / 255, float(rgb >> 8 & 0xff) / 255, float(rgb & 0xff) / 255, alpha};
}
} // namespace

// One object per color: views compare dynamic colors by identity.
namespace ink {
#define INK(NAME, LIGHT, DARK)                                                                                         \
    const Color &NAME() {                                                                                              \
        static const Color c = adaptive([](bool light) { return light ? LIGHT : DARK; });                              \
        return c;                                                                                                      \
    }
INK(primary, hex(0x0a0f1c), hex(0xffffff))
INK(secondary, hex(0x1e2638), hex(0xedf3ff))
INK(muted, hex(0x283146), hex(0xdbe5f8))
INK(subtle, hex(0x101c38, 0.048f), hex(0xe2ecff, 0.055f))
INK(well, hex(0x101c38, 0.058f), hex(0xe2ecff, 0.072f))
INK(wellHover, hex(0x101c38, 0.095f), hex(0xe2ecff, 0.120f))
INK(wellPressed, hex(0x101c38, 0.140f), hex(0xe2ecff, 0.175f))
INK(tileBadgeOff, hex(0x101c38, 0.085f), hex(0xe2ecff, 0.125f))
INK(hover, hex(0x101c38, 0.085f), hex(0xe2ecff, 0.115f))
INK(pressed, hex(0x101c38, 0.135f), hex(0xe2ecff, 0.170f))
INK(raised, hex(0xffffff, 0.84f), hex(0xeef3ff, 0.170f))
INK(hairline, hex(0x101c38, 0.11f), hex(0xe2ecff, 0.14f))
INK(groove, hex(0x101c38, 0.13f), hex(0xe6eeff, 0.16f))
INK(cobalt, hex(0x2b6cf6), hex(0x4f8bff))
INK(cobaltText, hex(0x0d287a), hex(0xe8f2ff))
INK(cobaltTint, hex(0x2b6cf6, 0.14f), hex(0x4f8bff, 0.23f))
INK(cobaltHover, hex(0x2b6cf6, 0.20f), hex(0x4f8bff, 0.30f))
INK(cobaltPressed, hex(0x2b6cf6, 0.26f), hex(0x4f8bff, 0.37f))
INK(sliderFill, hex(0x2b6cf6, 0.20f), hex(0x4f8bff, 0.32f))
INK(sliderDim, hex(0x101c38, 0.10f), hex(0xe2ecff, 0.12f))
INK(emerald, hex(0x059669), hex(0x34d399))
INK(emeraldTint, hex(0x059669, 0.14f), hex(0x34d399, 0.22f))
INK(amber, hex(0xd97706), hex(0xfbbf24))
INK(coral, hex(0xe11d48), hex(0xfb7185))
INK(coralText, hex(0x63041c), hex(0xffe6ec))
INK(coralTint, hex(0xe11d48, 0.105f), hex(0xfb7185, 0.22f))
#undef INK
const Color &white() { static const Color c = Color::white(); return c; }
const Color &clear() { static const Color c = Color::clear(); return c; }
} // namespace ink

void motion::run(double seconds, bool animated, const std::function<void()> &change) {
    if (animated) View::animateSpring(seconds, 0, 0, 0, {}, change);
    else View::performWithoutAnimation(change);
}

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

std::shared_ptr<VisualEffectView> makeGlass(double radius) {
    auto view = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(GlassEffectStyle::Clear));
    view->setContinuousCornerRadius(radius);
    // Crystal-clear translucent atmospheric veil: lets LumenGlass Clear refraction & bezel bending shine through
    static const Color veil = adaptive([](bool light) { return light ? hex(0xf6f9ff, 0.29f) : hex(0x0b1020, 0.32f); });
    view->contentView()->setBackgroundColor(veil);
    setCorner(*view->contentView(), radius);
    return view;
}

std::shared_ptr<LinuxTextField> makeField(const std::string &placeholder, double points, double inset) {
    auto field = std::make_shared<LinuxTextField>();
    field->setFont(Font::systemFont(points));
    field->setTextColor(ink::primary());
    field->setTintColor(ink::cobalt());
    field->setPlaceholder(placeholder);
    field->setPlaceholderColor(ink::muted());
    field->setContentInsets({0, inset, 0, inset});
    // The field tints a template image with the vibrant secondary label color
    if (const auto glass = symbol("magnifyingglass", points)) field->setLeadingImage(glass->withTintColor(ink::muted()));
    return field;
}

double textWidth(const Label &label) { return std::ceil(label.sizeThatFits({1000, 100}).width); }

void setCorner(View &view, double radius) {
    view.layer()->setCornerRadius(radius);
    view.layer()->setCornerCurve(ipr::CornerCurve::Continuous);
}

void reveal(ScrollView &scroll, ipr::Rect rect, bool animated) {
    const double height = scroll.bounds().size.height;
    const double limit = std::max(0.0, scroll.contentSize().height - height);
    double y = scroll.contentOffset().y;
    if (rect.origin.y < y) y = rect.origin.y;
    else if (rect.origin.y + rect.size.height > y + height) y = rect.origin.y + rect.size.height - height;
    y = std::clamp(y, 0.0, limit);
    if (y != scroll.contentOffset().y) scroll.setContentOffset({0, y}, animated);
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
    const bool hasImage = image != nullptr;
    image_->setContentGravity(ipr::ContentGravity::ResizeAspect);
    image_->setImage(std::move(image));
    image_->setHidden(!hasImage);
    letter_->setHidden(hasImage);
    letter_->setText(hasImage ? "" : firstLetter(name));
    setBackgroundColor(hasImage ? ink::clear() : ink::hover());
    setNeedsLayout();
}

void IconView::showSymbol(std::string_view name, double points, const Color &tint) {
    image_->setContentGravity(ipr::ContentGravity::Center);
    image_->setTintColor(tint);
    image_->setImage(symbol(name, points));
    image_->setHidden(false);
    letter_->setHidden(true);
    setBackgroundColor(ink::clear());
    setNeedsLayout();
}

void IconView::layoutSubviews() {
    if (bounds().size.width < 1) return; // not placed yet, and no font is that small
    image_->setFrame(bounds());
    letter_->setFrame(bounds());
    letter_->setFont(Font::systemFont(std::round(bounds().size.width * 0.44), FontWeight::Semibold));
    setCorner(*this, bounds().size.width * 0.26);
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

std::shared_ptr<Tile> Tile::button(std::string_view symbolName, double points, double radius) {
    auto tile = create(radius);
    tile->setSymbol(symbolName, points, ink::secondary());
    return tile;
}

std::shared_ptr<Tile> Tile::soft(std::string_view symbolName, double points) {
    auto tile = button(symbolName, points);
    tile->setColors(softColors());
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

double Tile::titleWidth() const { return title_ ? textWidth(*title_) : 0; }

void Tile::setColors(Colors colors) {
    colors_ = std::move(colors);
    update();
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
        const double scale = wasHighlighted_ ? 0.97 : 1;
        motion::run(motion::press, true, [&] { setTransform(ipr::Transform3D::scale(scale, scale)); });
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
    const Color &color = isHighlighted() ? colors_.pressed : hovered_ ? colors_.hover : colors_.rest;
    if (!(backgroundColor() == color)) setBackgroundColor(color);
}

} // namespace os_shell::menus
