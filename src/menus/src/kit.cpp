#include "kit.hpp"

#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "os_shell/accent.hpp"
#include "os_shell/glass.hpp"
#include "os_shell/ink.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace os_shell::menus {

using namespace uiui;

// ---- Colors ----

namespace {
Color white(float dark, float darkAlpha, float light, float lightAlpha) {
    return Color::dynamic([=](const TraitCollection &traits) {
        const bool isDark = traits.userInterfaceStyle == UserInterfaceStyle::Dark;
        return Color::withWhite(isDark ? dark : light).withAlphaComponent(isDark ? darkAlpha : lightAlpha);
    });
}
} // namespace

namespace tone {
#define TONE(NAME, DARK, DARK_ALPHA, LIGHT, LIGHT_ALPHA)                                                               \
    const Color &NAME() {                                                                                              \
        static const Color color = white(DARK, DARK_ALPHA, LIGHT, LIGHT_ALPHA);                                        \
        return color;                                                                                                  \
    }
TONE(ink, 1, 1, 0, .70f)
TONE(sub, 1, .86f, 0, .70f)
TONE(fill, 1, .11f, 1, .70f)
TONE(over, 1, .18f, 1, .90f)
TONE(paper, .07f, 1, .96f, 1)
#undef TONE
const Color &part() {
    static const Color color = Color::dynamic([](const TraitCollection &traits) {
        return accent::glassPart(traits.userInterfaceStyle != UserInterfaceStyle::Dark);
    });
    return color;
}
const Color &solid() {
    static const Color color = Color::dynamic([](const TraitCollection &traits) {
        return traits.userInterfaceStyle == UserInterfaceStyle::Dark ? Color::withWhite(1, .70f) : accent::lightSolid(.86f);
    });
    return color;
}
const Color &clear() {
    static const Color color = Color::clear();
    return color;
}
} // namespace tone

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

std::shared_ptr<const Image> symbol(std::string_view name, double points, ImageSymbolWeight weight, double scale) {
    if (name.empty()) return nullptr;
    auto configuration = ImageSymbolConfiguration::withPointSize(points, weight);
    if (scale > 0) configuration = configuration.applying(ImageSymbolConfiguration::withDisplayScale(scale));
    return Image::systemNamed(name, configuration);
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

ipr::Rect frameOf(const View &view) {
    const auto size = view.bounds().size;
    const auto center = view.center();
    return {center.x - size.width / 2, center.y - size.height / 2, size.width, size.height};
}

double scaleOf(const View &view) { return std::max(1.0, view.traitCollection().displayScale); }

void ease(double seconds, const std::function<void()> &change, std::function<void(bool)> done) {
    View::animate(seconds, 0, AnimationOptions(AnimationCurve::EaseOut, 1, false, false, false, true), change, std::move(done));
}

void setCorner(View &view, double radius) {
    view.layer()->setCornerRadius(radius);
    view.layer()->setCornerCurve(ipr::CornerCurve::Continuous);
}

void lift(View &view) {
    view.layer()->setShadowColor({0, 0, 0, 1});
    view.layer()->setShadowOpacity(.14f);
    view.layer()->setShadowRadius(3);
    view.layer()->setShadowOffset({0, 1});
}

double textWidth(const Label &label) { return std::ceil(label.sizeThatFits({1000, 100}).width); }

void Glass::setFrame(ipr::Rect frame) const {
    sheet->setFrame(frame);
    body->setFrame({0, 0, frame.size.width, frame.size.height});
}

Glass makeGlass(double radius) {
    Glass glass{makeShellGlass(radius), std::make_shared<View>()};
    TraitCollection plain;
    plain.vibrancy = UserInterfaceVibrancy::None;
    plain.userInterfaceRenderingMode = UserInterfaceRenderingMode::Standard;
    glass.body->setTraitOverrides(plain);
    glass.body->setTintColor(tone::ink());
    glass.sheet->contentView()->addSubview(glass.body);
    return glass;
}

std::shared_ptr<Label> makeLabel(double points, FontWeight weight, const Color &color, TextAlignment alignment) {
    auto label = std::make_shared<InkLabel>();
    label->setFont(Font::systemFont(points, weight));
    label->setTextColor(color);
    label->setTextAlignment(alignment);
    label->setUserInteractionEnabled(false);
    return label;
}

void reveal(ScrollView &scroll, ipr::Rect rect) {
    const double height = scroll.bounds().size.height;
    double y = scroll.contentOffset().y;
    if (rect.origin.y < y) y = rect.origin.y;
    else if (rect.origin.y + rect.size.height > y + height) y = rect.origin.y + rect.size.height - height;
    y = std::clamp(y, 0.0, std::max(0.0, scroll.contentSize().height - height));
    if (y != scroll.contentOffset().y) scroll.setContentOffset({0, y}, false);
}

bool HoverFilter::moved(ipr::Point point) {
    const bool moved = last_ && (std::abs(point.x - last_->x) > 0.5 || std::abs(point.y - last_->y) > 0.5);
    last_ = point;
    return moved;
}

// ---- SymbolView ----

std::shared_ptr<SymbolView> SymbolView::create(std::string_view name, double points, ImageSymbolWeight weight) {
    auto view = std::make_shared<SymbolView>();
    view->points_ = points;
    view->weight_ = weight;
    view->setTintColor(tone::ink());
    view->setContentGravity(ipr::ContentGravity::Center);
    view->setUserInteractionEnabled(false);
    view->show(name);
    return view;
}

void SymbolView::show(std::string_view name) {
    if (name == name_) return;
    name_ = name;
    compose();
}

void SymbolView::compose() {
    setImage(symbol(name_, points_, weight_, scaleOf(*this)));
    shadeInk(*this);
}

void SymbolView::traitCollectionDidChange(const TraitCollection &previous) {
    ImageView::traitCollectionDidChange(previous);
    if (previous.displayScale != traitCollection().displayScale) compose();
}

// ---- PanelButton ----

std::shared_ptr<PanelButton> PanelButton::create(Style style, std::function<void()> action) {
    auto button = std::make_shared<PanelButton>();
    button->style_ = std::move(style);
    button->image_ = symbol(button->style_.symbol, button->style_.symbolPoints, ImageSymbolWeight::Semibold);
    setCorner(*button, button->style_.height / 2);
    if (button->style_.leading) {
        // Titles below one another begin in one line, whatever their symbols measure
        button->setContentHorizontalAlignment(ButtonHorizontalAlignment::Left);
        button->glyph_ = put(*button, SymbolView::create(button->style_.symbol, button->style_.symbolPoints, ImageSymbolWeight::Semibold),
                             {button->style_.inset, button->style_.height / 2 - 10, 20, 20});
        button->image_ = nullptr;
    }
    button->setPointerInteractionEnabled(true);
    button->setAction(std::move(action));
    button->update();
    return button;
}

std::shared_ptr<PanelButton> PanelButton::round(
    std::string_view symbol, double size, double points, std::function<void()> action, Look look
) {
    return create({.title = {}, .symbol = std::string(symbol), .height = size, .symbolPoints = points, .look = look}, std::move(action));
}

void PanelButton::setAction(std::function<void()> action) {
    Button::setAction([action = std::move(action)](const auto &) {
        const auto run = action; // which may take this button away
        if (run) run();
    });
}

void PanelButton::setTitle(std::string title) {
    if (title == style_.title) return;
    style_.title = std::move(title);
    update();
}

void PanelButton::setSymbol(std::string_view name) {
    if (name == style_.symbol) return;
    style_.symbol = name;
    if (glyph_) return glyph_->show(name);
    image_ = symbol(name, style_.symbolPoints, ImageSymbolWeight::Semibold, scaleOf(*this));
    update();
}

void PanelButton::setLook(Look look) {
    if (look == style_.look) return;
    style_.look = look;
    update();
}

void PanelButton::setFocused(bool focused) {
    if (focused == focused_) return;
    focused_ = focused;
    update();
}

void PanelButton::settle() {
    if (!hovered_) return;
    hovered_ = false;
    update();
}

void PanelButton::update() {
    const bool titled = !style_.title.empty(), solid = focused_ || style_.look == Look::Solid;
    ButtonConfiguration next;
    next.style = solid ? ButtonConfiguration::Style::Filled
                 : style_.look == Look::Fill ? ButtonConfiguration::Style::Gray : ButtonConfiguration::Style::Plain;
    if (titled) next.title = style_.title;
    next.image = image_;
    next.imagePadding = titled ? 6 : 0;
    next.cornerRadius = style_.height / 2;
    next.contentInsets = titled ? ButtonInsets{0, style_.inset + (glyph_ ? 30 : 0), 0, style_.inset} : ButtonInsets{};
    next.titleFont = Font::systemFont(style_.points, FontWeight::Semibold);
    next.foregroundColor = solid ? tone::paper() : tone::ink();
    next.backgroundColor = solid ? tone::solid()
                           : style_.look == Look::Fill ? (hovered_ ? tone::over() : tone::fill())
                                                       : (hovered_ ? tone::fill() : tone::clear());
    if (glyph_) glyph_->setTintColor(*next.foregroundColor);
    setConfiguration(std::move(next));
    if (style_.look == Look::Fill && !solid) lift(*this);
    else layer()->setShadowOpacity(0);
}

void PanelButton::layoutSubviews() {
    Button::layoutSubviews();
    // The button makes the background of its configuration here, above what was there before
    if (glyph_ && allSubviews().back() != glyph_) addSubview(glyph_);
    shadeInkIn(*this);
}

void PanelButton::traitCollectionDidChange(const TraitCollection &previous) {
    Button::traitCollectionDidChange(previous);
    shadeInkIn(*this);
    if (!glyph_ && previous.displayScale != traitCollection().displayScale)
        image_ = symbol(style_.symbol, style_.symbolPoints, ImageSymbolWeight::Semibold, scaleOf(*this));
    else return;
    update();
}

std::optional<PointerStyle> PanelButton::pointerInteractionStyleForRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &) {
    return PointerStyle::systemPointerStyle(); // neither lifted nor enlarged
}

void PanelButton::pointerInteractionWillEnterRegion(
    PointerInteraction &, const std::shared_ptr<PointerRegion> &, PointerInteractionAnimator &
) {
    hovered_ = true;
    update();
    if (onHover) onHover(true);
}

void PanelButton::pointerInteractionWillExitRegion(
    PointerInteraction &, const std::shared_ptr<PointerRegion> &, PointerInteractionAnimator &
) {
    hovered_ = false;
    update();
    if (onHover) onHover(false);
}

ipr::Rect PanelButton::titleRectForContentRect(ipr::Rect content) const {
    auto title = Button::titleRectForContentRect(content);
    const double end = content.origin.x + content.size.width;
    title.origin.x = std::max(title.origin.x, content.origin.x);
    title.size.width = std::min(title.size.width, end - title.origin.x);
    return title;
}

// ---- The pill and the segments ----

std::shared_ptr<LiquidLensView> makePill() {
    auto pill = std::make_shared<LiquidLensView>(LiquidLensStyle::Large);
    pill->setUserInteractionEnabled(false);
    pill->setRestingBackgroundColor(tone::fill());
    pill->setRestingShadow(LiquidLensRestingShadow{.color = Color::black(), .opacity = .14f, .radius = 3, .offset = {0, 1}});
    return pill;
}

void placePill(LiquidLensView &pill, ipr::Rect frame) {
    View::performWithoutAnimation([&] {
        if (pill.bounds().size != frame.size) {
            pill.setBounds({0, 0, frame.size.width, frame.size.height});
            pill.setLensGeometry({frame.size.width / 2, frame.size.height / 2}, frame.size, frame.size);
        }
        pill.setCenter({frame.origin.x + frame.size.width / 2, frame.origin.y + frame.size.height / 2});
    });
}

std::shared_ptr<PanelSegments> PanelSegments::create() { return std::make_shared<PanelSegments>(); }

// The control writes in the system's opaque label color. All of its titles are in one view.
void PanelSegments::dress(View &view) {
    const auto &name = view.layer()->name();
    if (name == "SegmentContentComposition") {
        view.setAlpha(float(tone::ink().components(traitCollection()).alpha));
        setInkShadow(view, isWhiteInk(tone::ink(), traitCollection()));
    }
    // Under the pointer a segment shows a lens of its own
    if (name == "SegmentSelectionIndicator") static_cast<LiquidLensView &>(view).setRestingBackgroundColor(tone::fill());
    for (const auto &child : view.allSubviews()) dress(*child);
}

void PanelSegments::layoutSubviews() {
    SegmentedControl::layoutSubviews();
    if (const auto lens = liquidLensView(); lens && !dressed_) { // it is not there from the start
        dressed_ = true;
        lens->setRestingBackgroundColor(tone::fill());
        lens->setRestingShadow(LiquidLensRestingShadow{.color = Color::black(), .opacity = .14f, .radius = 3, .offset = {0, 1}});
    }
    View::performWithoutAnimation([this] { dress(*this); });
}

void PanelSegments::traitCollectionDidChange(const TraitCollection &previous) {
    SegmentedControl::traitCollectionDidChange(previous);
    View::performWithoutAnimation([this] { dress(*this); });
}

void PanelSegments::pointerInteractionWillEnterRegion(
    PointerInteraction &interaction, const std::shared_ptr<PointerRegion> &region, PointerInteractionAnimator &animator
) {
    SegmentedControl::pointerInteractionWillEnterRegion(interaction, region, animator);
    View::performWithoutAnimation([this] { dress(*this); });
}

// ---- The rest ----

std::shared_ptr<ProgressView> makeProgress() {
    auto view = std::make_shared<ProgressView>();
    view->setProgressTintColor(tone::part());
    view->setTrackTintColor(rail(Color::systemFill()));
    view->setUserInteractionEnabled(false);
    return view;
}

std::shared_ptr<LinuxTextField> makeField(const std::string &placeholder) {
    auto field = std::make_shared<LinuxTextField>();
    InkWatch::on(*field);
    field->setFont(Font::systemFont(13, FontWeight::Medium));
    field->setTextColor(tone::ink());
    field->setTintColor(tone::ink());
    field->setPlaceholder(placeholder);
    field->setPlaceholderColor(tone::sub());
    field->setContentInsets({0, 14, 0, 14});
    field->setBackgroundColor(tone::fill());
    setCorner(*field, 17);
    lift(*field);
    return field;
}

void setFieldSymbol(LinuxTextField &field, double scale) {
    // A plain template would get the system's secondary color
    if (const auto glass = symbol("magnifyingglass", 14, ImageSymbolWeight::Medium, scale))
        field.setLeadingImage(glass->withTintColor(tone::ink()));
}

} // namespace os_shell::menus
