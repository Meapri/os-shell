#include "widgets.hpp"

#include "UiUi/Text/StringLayout/StringLayout.h"
#include "UiUi/Views/ScrollView/ScrollEdgeEffect.h"

#include <algorithm>
#include <cmath>

namespace os_shell::agent {
using namespace uiui;

namespace ink {
Color adaptive(unsigned dark, unsigned light, float darkAlpha, float lightAlpha) {
    return Color::dynamic([=](const TraitCollection &traits) {
        const bool isDark = traits.userInterfaceStyle == UserInterfaceStyle::Dark;
        const unsigned rgb = isDark ? dark : light;
        return Color(float(rgb >> 16) / 255, float((rgb >> 8) & 255) / 255, float(rgb & 255) / 255,
                     isDark ? darkAlpha : lightAlpha);
    });
}

namespace {
Color primaryAt(float alpha) { return adaptive(0xfff9f1, 0x201b18, alpha, alpha); }
Color pointAt(float alpha) { return adaptive(0xffc297, 0x8d3c1c, alpha, alpha); }
} // namespace

Color primary() { return primaryAt(1); }
Color sub() { return adaptive(0xe9dbcd, 0x483c35); }
Color muted() { return sub(); }
Color point() { return pointAt(1); }
Color wait() { return adaptive(0xf5d08d, 0x744a07); }
Color danger() { return adaptive(0xffbdbb, 0x942e39); }
Color support() { return adaptive(0x413933, 0xe6dccd); }
Color solid() { return adaptive(0xffc297, 0xba4b21); }
Color onSolid() { return adaptive(0x201b18, 0xffffff); }
Color divider() { return primaryAt(.16f); }
Color hover() { return primaryAt(.05f); }
Color press() { return primaryAt(.09f); }
Color chosen(bool hovered, bool pressed) { return pointAt(pressed ? .12f : hovered ? .095f : .07f); }
Color veil() { return adaptive(0x211e1a, 0xfcf7ee, .055f, .045f); }
} // namespace ink

namespace {
// Each weight is a face of its own; asking for one by family gives the nearest system match.
Font face(const char *name, FontWeight weight) {
    return Font::named(name, 14).value_or(Font::systemFont(14, weight));
}

double pixelScale(const View &view) {
    return std::max(1., view.traitCollection().displayScale);
}

// The coverage of a drawing, `grown` pixels wider on every side, as a template image.
class Halo final : public ipr::ImageSource {
    public:
    static std::shared_ptr<const Image> around(const std::shared_ptr<const Image> &drawing, double displayScale,
                                               size_t padding) {
        if (!drawing || !drawing->source()) return nullptr;
        const auto size = drawing->pixelSize();
        std::vector<uint8_t> pixels;
        if (size.width < 1 || size.height < 1 ||
            !drawing->source()->rasterize(size_t(size.width), size_t(size.height), size, pixels)) return nullptr;
        auto halo = std::make_shared<Halo>();
        halo->grow(pixels, long(size.width), long(size.height), drawing->scale() / displayScale, long(padding));
        return Image::fromSource(halo, drawing->scale())->withRenderingMode(ImageRenderingMode::AlwaysTemplate);
    }

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }

    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(width_) || height < size_t(height_)) return false;
        pixels.assign(width * height * 4, 0);
        write(0, 0, width_, height_, pixels.data(), width * 4);
        return true;
    }

    bool rasterizeRegion(ipr::Rect region, std::vector<uint8_t> &pixels) const override {
        const auto [origin, size] = region;
        for (const double value : {origin.x, origin.y, size.width, size.height})
            if (value < 0 || value != std::floor(value)) return false;
        if (size.width < 1 || size.height < 1 || origin.x + size.width > double(width_) ||
            origin.y + size.height > double(height_)) return false;
        pixels.resize(size_t(size.width) * size_t(size.height) * 4);
        write(long(origin.x), long(origin.y), long(size.width), long(size.height), pixels.data(),
              size_t(size.width) * 4);
        return true;
    }

    private:
    void grow(const std::vector<uint8_t> &pixels, long width, long height, double radius, long padding) {
        width_ = width + 2 * padding;
        height_ = height + 2 * padding;
        coverage_.assign(size_t(width_ * height_), 0);
        const long reach = long(std::ceil(radius));
        struct Tap { long x, y; float weight; };
        std::vector<Tap> taps;
        for (long y = -reach; y <= reach; ++y)
            for (long x = -reach; x <= reach; ++x)
                if (const double w = std::clamp(radius + 1 - std::hypot(double(x), double(y)), 0., 1.); w > 0)
                    taps.push_back({x, y, float(w)});
        for (long y = 0; y < height; ++y) {
            for (long x = 0; x < width; ++x) {
                const uint8_t alpha = pixels[size_t(y * width + x) * 4 + 3];
                if (!alpha) continue;
                for (const auto &tap : taps) {
                    const long column = x + padding + tap.x, row = y + padding + tap.y;
                    if (column < 0 || row < 0 || column >= width_ || row >= height_) continue;
                    auto &cover = coverage_[size_t(row * width_ + column)];
                    cover = std::max(cover, uint8_t(std::lround(float(alpha) * tap.weight)));
                }
            }
        }
    }

    void write(long x, long y, long width, long height, uint8_t *out, size_t stride) const {
        for (long row = 0; row < height; ++row)
            for (long column = 0; column < width; ++column)
                std::fill_n(out + size_t(row) * stride + size_t(column) * 4, 4,
                            coverage_[size_t((y + row) * width_ + x + column)]);
    }

    long width_ = 0, height_ = 0;
    std::vector<uint8_t> coverage_;
};

std::shared_ptr<ImageView> makeHalo() {
    auto halo = std::make_shared<ImageView>();
    halo->setTintColor(ink::support());
    halo->setUserInteractionEnabled(false);
    return halo;
}
} // namespace

Font font(double size, FontWeight weight) {
    static const auto regular = face("Pretendard-Regular", FontWeight::Regular);
    static const auto medium = face("Pretendard-Medium", FontWeight::Medium);
    static const auto semibold = face("Pretendard-SemiBold", FontWeight::Semibold);
    return (weight == FontWeight::Regular ? regular : weight == FontWeight::Medium ? medium : semibold).withSize(size);
}

Font mono(double size, FontWeight weight) {
    static const auto regular = face("NotoSansMono-Regular", FontWeight::Regular);
    static const auto medium = face("NotoSansMono-Medium", FontWeight::Medium);
    return (weight == FontWeight::Regular ? regular : medium).withSize(size);
}

LabelPtr makeLabel(Font face, Color color, std::string text) {
    auto label = std::make_shared<Label>();
    label->setShouldAdaptToMaterials(false);
    label->setFont(std::move(face));
    label->setTextColor(std::move(color));
    label->setLineBreakMode(LineBreakMode::TruncatingTail);
    label->setText(std::move(text));
    return label;
}

ViewPtr makeFill(Color color, double radius) {
    auto view = std::make_shared<View>();
    view->setBackgroundColor(std::move(color));
    view->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    view->layer()->setCornerRadius(radius);
    return view;
}

std::shared_ptr<const Image> symbol(std::string_view name, double size) {
    return Image::systemNamed(name, ImageSymbolConfiguration::withPointSize(size, ImageSymbolWeight::Medium));
}

std::shared_ptr<LinuxTextField> makeField(double size) {
    auto field = std::make_shared<LinuxTextField>();
    field->setFont(font(size));
    field->setTextColor(ink::primary());
    field->setPlaceholderColor(ink::sub());
    field->setTintColor(ink::point());
    field->setContentInsets({0, 0, 0, 4});
    return field;
}

// ---- InkText ----

std::shared_ptr<InkText> InkText::create(Font face, Color color, std::string text) {
    auto view = std::make_shared<InkText>();
    view->setUserInteractionEnabled(false);
    view->halo_ = makeHalo();
    view->label_ = makeLabel(std::move(face), std::move(color), std::move(text));
    view->addSubview(view->halo_);
    view->addSubview(view->label_);
    return view;
}

void InkText::invalidate() {
    stale_ = true;
    setNeedsLayout();
}

void InkText::setText(std::string text) {
    if (label_->text() == text && !label_->attributedText()) return;
    label_->setText(std::move(text));
    invalidate();
}

void InkText::setAttributedText(AttributedString text) {
    if (label_->attributedText() == text) return;
    label_->setAttributedText(std::move(text));
    invalidate();
}

void InkText::setFont(Font face) {
    if (label_->font() == face) return;
    label_->setFont(std::move(face));
    invalidate();
}

void InkText::setTextColor(Color color) { label_->setTextColor(std::move(color)); }

void InkText::setTextAlignment(TextAlignment alignment) {
    label_->setTextAlignment(alignment);
    invalidate();
}

void InkText::setNumberOfLines(size_t lines) {
    label_->setNumberOfLines(lines);
    invalidate();
}

// The text as Label sets it in this size: centered on a whole pixel, the first baseline on one too.
struct InkText::Set {
    std::shared_ptr<const StringLayout> layout;
    double offset = 0;
};

std::optional<InkText::Set> InkText::compose(ipr::Size size) const {
    if (label_->text().empty() || size.width <= 0 || size.height <= 0) return std::nullopt;
    TextAttributes defaults;
    defaults.font = label_->font();
    defaults.foregroundColor = Color::white();
    ParagraphStyle paragraph;
    paragraph.alignment = label_->textAlignment();
    paragraph.lineBreakMode = label_->lineBreakMode();
    defaults.paragraphStyle = paragraph;
    typeset::LayoutConstraints constraints;
    constraints.size = {std::max(1., size.width), std::max(1., size.height)};
    constraints.maximumNumberOfLines = label_->numberOfLines();
    auto layout = StringLayout::create(label_->attributedText().value_or(AttributedString(label_->text())),
                                       traitCollection(), constraints, defaults);
    if (!layout || layout->lines().empty()) return std::nullopt;
    const double scale = pixelScale(*this);
    const double height = std::ceil(layout->size().height * scale) / scale;
    const double top = std::floor((size.height - height) / 2 * scale + .5) / scale;
    const double baseline = layout->lines().front().baseline.y;
    return Set{layout, top + std::round(baseline * scale) / scale - baseline};
}

std::optional<InkText::Tail> InkText::tail() const {
    const auto set = compose(bounds().size);
    if (!set) return std::nullopt;
    const auto &line = set->layout->lines().back();
    return Tail{line.baseline.x + line.width, line.baseline.y + set->offset, set->layout->isTruncated()};
}

void InkText::layoutSubviews() {
    const auto size = bounds().size;
    label_->setFrame(bounds());
    if (!stale_ && size == drawn_) return;
    stale_ = false;
    drawn_ = size;
    const auto set = compose(size);
    if (!set) {
        halo_->setImage(nullptr);
        return;
    }
    const double scale = pixelScale(*this), edge = 2 / scale;
    halo_->setImage(Halo::around(set->layout->image({size.width + 2 * edge, size.height + 2 * edge}, scale,
                                                    {edge, edge + set->offset}), scale, 0));
    const auto drawn = halo_->image() ? halo_->image()->size() : ipr::Size{};
    halo_->setFrame({-edge, -edge, drawn.width, drawn.height});
}

void InkText::traitCollectionDidChange(const TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    if (previous.displayScale != traitCollection().displayScale) invalidate();
}

// ---- InkIcon ----

std::shared_ptr<InkIcon> InkIcon::create(std::string_view name, double size, Color color) {
    auto view = std::make_shared<InkIcon>();
    view->setUserInteractionEnabled(false);
    view->size_ = size;
    view->halo_ = makeHalo();
    view->icon_ = std::make_shared<ImageView>();
    view->icon_->setUserInteractionEnabled(false);
    view->addSubview(view->halo_);
    view->addSubview(view->icon_);
    view->setColor(std::move(color));
    view->setSymbol(name);
    return view;
}

void InkIcon::setSymbol(std::string_view name) {
    if (name == name_) return;
    name_ = name;
    image_ = name.empty() ? nullptr : symbol(name, size_);
    icon_->setImage(image_);
    stale_ = true;
    setNeedsLayout();
}

void InkIcon::setColor(Color color) { icon_->setTintColor(std::move(color)); }

void InkIcon::setSupported(bool supported) {
    supported_ = supported;
    halo_->setHidden(!supported);
}

void InkIcon::layoutSubviews() {
    if (!image_) {
        halo_->setImage(nullptr);
        return;
    }
    const double scale = pixelScale(*this);
    const auto size = image_->size();
    const auto snap = [&](double value) { return std::round(value * scale) / scale; };
    const ipr::Rect frame{snap((bounds().size.width - size.width) / 2), snap((bounds().size.height - size.height) / 2),
                          size.width, size.height};
    icon_->setFrame(frame);
    if (stale_ && supported_) {
        constexpr size_t padding = 4;
        halo_->setImage(Halo::around(image_, scale, padding));
        stale_ = false;
    }
    if (const auto &halo = halo_->image()) {
        const auto grown = halo->size();
        halo_->setFrame({frame.origin.x - (grown.width - size.width) / 2,
                         frame.origin.y - (grown.height - size.height) / 2, grown.width, grown.height});
    }
}

void InkIcon::traitCollectionDidChange(const TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    if (previous.displayScale == traitCollection().displayScale) return;
    stale_ = true;
    setNeedsLayout();
}

// ---- Buttons ----

std::shared_ptr<Hover> Hover::install(View &view, Changed changed) {
    auto hover = std::make_shared<Hover>();
    hover->changed_ = std::move(changed);
    view.addInteraction(std::make_shared<PointerInteraction>(hover));
    return hover;
}

void wash(const ViewPtr &view, Color color, bool entering, bool animated) {
    const auto change = [&] { view->setBackgroundColor(color); };
    if (animated) View::animate(entering ? .08 : .11, 0, AnimationCurve::EaseOut, change);
    else View::performWithoutAnimation(change);
}

std::shared_ptr<InkButton> InkButton::create(Look look, agent::Action action) {
    auto button = std::make_shared<InkButton>();
    button->wash_ = makeFill(Color::clear(), 12);
    button->wash_->setUserInteractionEnabled(false);
    button->icon_ = InkIcon::create({}, look.iconSize, look.color);
    button->trailing_ = InkIcon::create({}, 12, look.color);
    button->title_ = InkText::create(font(look.size), look.color);
    for (const ViewPtr &part : {button->wash_, ViewPtr(button->icon_), ViewPtr(button->trailing_), ViewPtr(button->title_)})
        button->addSubview(part);
    button->hover_ = Hover::install(*button, [weak = std::weak_ptr<View>(button->shared_from_this())](bool inside) {
        if (const auto self = std::static_pointer_cast<InkButton>(weak.lock())) {
            self->hovered_ = inside;
            self->paint(true);
        }
    });
    button->setAction([perform = std::move(action)](const auto &) { perform(); });
    button->setLook(std::move(look));
    return button;
}

void InkButton::setLook(Look look) {
    look_ = std::move(look);
    const auto color = look_.solid ? ink::onSolid() : look_.color;
    icon_->setSymbol(look_.icon);
    icon_->setHidden(look_.icon.empty());
    icon_->setSupported(!look_.solid);
    icon_->setColor(color);
    trailing_->setSymbol(look_.trailing);
    trailing_->setHidden(look_.trailing.empty());
    trailing_->setColor(color);
    title_->setFont(font(look_.size, look_.strong ? FontWeight::Semibold : FontWeight::Medium));
    title_->setTextColor(color);
    title_->setText(look_.title);
    title_->setHidden(look_.title.empty());
    paint(false);
    setNeedsLayout();
}

double InkButton::fittingWidth() const {
    double width = 2 * kInset;
    if (!look_.icon.empty()) width += 20;
    if (!look_.title.empty()) width += std::ceil(title_->textWidth()) + (look_.icon.empty() ? 0 : look_.titleX ? look_.titleX - 20 : 8);
    if (!look_.trailing.empty()) width += 16 + (look_.title.empty() ? 0 : 4);
    return width;
}

void InkButton::setPlate(double radius) {
    plate_ = radius;
    setNeedsLayout();
}

void InkButton::layoutSubviews() {
    Button::layoutSubviews();
    const auto size = bounds().size;
    const bool round = !plate_ && (look_.title.empty() || look_.solid);
    const double height = round || plate_ ? size.height : std::min(size.height, 40.);
    wash_->setFrame({0, (size.height - height) / 2, size.width, height});
    wash_->layer()->setCornerRadius(round ? std::min(size.width, height) / 2 : plate_ ? plate_ : 12);
    double x = look_.spread ? kInset : std::max(0., (size.width - fittingWidth()) / 2) + kInset;
    if (!look_.icon.empty()) {
        icon_->setFrame({x, (size.height - 20) / 2, 20, 20});
        x += look_.titleX ? look_.titleX : 28;
    }
    const double tail = look_.trailing.empty() ? 0 : 20;
    const double room = std::max(0., size.width - x - kInset - tail);
    const double text = look_.spread ? room : std::min(room, std::ceil(title_->textWidth()));
    title_->setFrame({x, 0, text, size.height});
    if (tail) trailing_->setFrame({x + text + 4, (size.height - 16) / 2, 16, 16});
}

void InkButton::stateDidChange() {
    Button::stateDidChange();
    if (wash_) paint(false);
}

void InkButton::paint(bool animated) {
    const bool live = isEnabled();
    const auto color = look_.solid ? ink::solid()
                       : live && isHighlighted() ? ink::press()
                       : live && hovered_ ? ink::hover() : Color::clear();
    wash(wash_, color, hovered_, animated && !look_.solid);
}

void setBusy(const std::shared_ptr<ActivityIndicatorView> &indicator, bool running) {
    if (running && !indicator->isAnimating()) indicator->startAnimating();
    if (!running && indicator->isAnimating()) indicator->stopAnimating();
}

// ---- Tabs ----

namespace {
class TabSource final : public ipr::ImageSource {
    public:
    static constexpr double scale = 3;
    static constexpr ipr::Size size{94, 54};

    TabSource(std::string_view name, const std::string &title, bool selected) {
        icon_ = symbol(name, 20);
        icon_ = icon_ ? icon_->withTintColor(Color::white()) : nullptr;
        TextAttributes attributes;
        attributes.font = font(13, selected ? FontWeight::Semibold : FontWeight::Medium);
        attributes.foregroundColor = Color::white();
        if (const auto layout = StringLayout::create(AttributedString(title, attributes), {})) {
            const auto text = layout->size();
            title_ = layout->image({std::ceil(text.width), std::ceil(text.height)}, scale);
        }
    }

    ipr::Size pixelSize() const override { return {size.width * scale, size.height * scale}; }
    bool rasterizesOnOwningThread() const override { return true; }

    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(contentSize.width) || height < size_t(contentSize.height))
            return false;
        pixels.assign(width * height * 4, 0);
        return draw(icon_, 18, width, height, pixels) && draw(title_, 39, width, height, pixels);
    }

    private:
    static bool draw(const std::shared_ptr<const Image> &image, double middle, size_t width, size_t height,
                     std::vector<uint8_t> &pixels) {
        if (!image) return true;
        const auto drawn = image->pixelSize();
        std::vector<uint8_t> source;
        if (!image->source()->rasterize(size_t(drawn.width), size_t(drawn.height), drawn, source)) return false;
        // A symbol comes at a scale of its own.
        const double step = image->scale() / scale;
        const long columns = std::lround(drawn.width / step), rows = std::lround(drawn.height / step);
        const long left = std::lround((size.width * scale - double(columns)) / 2);
        const long top = std::lround(middle * scale - double(rows) / 2);
        for (long y = 0; y < rows; ++y) {
            for (long x = 0; x < columns; ++x) {
                const long column = left + x, row = top + y;
                if (column < 0 || row < 0 || column >= long(width) || row >= long(height)) continue;
                const long fromX = std::min(long(drawn.width) - 1, long((double(x) + .5) * step));
                const long fromY = std::min(long(drawn.height) - 1, long((double(y) + .5) * step));
                std::copy_n(&source[size_t(fromY * long(drawn.width) + fromX) * 4], 4,
                            &pixels[(size_t(row) * width + size_t(column)) * 4]);
            }
        }
        return true;
    }

    std::shared_ptr<const Image> icon_, title_;
};
} // namespace

TabBarItem tabItem(std::string identifier, std::string_view symbolName, const std::string &title) {
    const auto content = [&](bool selected) {
        auto drawing = std::make_shared<ipr::ImageContent>(std::make_shared<TabSource>(symbolName, title, selected));
        drawing->setScale(TabSource::scale);
        return drawing;
    };
    return {std::move(identifier), title, content(false), true, content(true)};
}

void quiet(ScrollView &scroll) {
    scroll.setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
    scroll.topEdgeEffect().setHidden(true);
    scroll.setShowsHorizontalScrollIndicator(false);
    scroll.setClipsToBounds(true);
    scroll.setDelaysContentTouches(false);
}

} // namespace os_shell::agent
