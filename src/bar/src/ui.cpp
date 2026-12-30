#include "ui.hpp"

#include "Scene/ImageContent.h"
#include "UiUi/Application/Application.h"
#include "UiUi/Application/Window.h"
#include "UiUi/Events/EventDispatcher.h"
#include "Vulkan/LayerRenderer.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace os_shell::bar::ui {

using namespace uiui;

// ---- Motion ----

void easeOut(double seconds, const std::function<void()> &changes, double delay) {
    View::animateSpring(seconds, 0, 2 * std::numbers::pi / seconds, delay, {}, changes);
}

ipr::Transform3D scaledFrom(PointD anchor, const RectD &frame, double scale) {
    auto small = ipr::Transform3D::scale(scale, scale);
    small.m41 = (anchor.x - frame.x - frame.width / 2) * (1 - scale);
    small.m42 = (anchor.y - frame.y - frame.height / 2) * (1 - scale);
    return small;
}

// ---- Images ----

namespace {
class RgbaSource final : public ipr::ImageSource {
    public:
    explicit RgbaSource(os_services::ImagePtr image) : image_(std::move(image)) {}

    ipr::Size pixelSize() const override { return {double(image_->width), double(image_->height)}; }

    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        const auto columns = std::min(width, size_t(std::lround(contentSize.width)));
        const auto rows = std::min(height, size_t(std::lround(contentSize.height)));
        if (columns == 0 || rows == 0) {
            return false;
        }
        pixels.assign(width * height * 4, 0);
        const bool exact = columns == size_t(image_->width) && rows == size_t(image_->height);
        for (size_t y = 0; y < rows; ++y) {
            uint8_t *out = &pixels[y * width * 4];
            for (size_t x = 0; x < columns; ++x, out += 4) {
                exact ? copy(int(x), int(y), out)
                      : sample((double(x) + 0.5) * image_->width / double(columns) - 0.5,
                               (double(y) + 0.5) * image_->height / double(rows) - 0.5, out);
            }
        }
        return true;
    }

    private:
    // One pixel as premultiplied BGRA
    void copy(int x, int y, uint8_t *out) const {
        const uint8_t *in = &image_->pixels[(size_t(y) * size_t(image_->width) + size_t(x)) * 4];
        const unsigned alpha = in[3];
        const auto channel = [&](int index) {
            return image_->premultiplied ? in[index] : uint8_t((in[index] * alpha + 127) / 255);
        };
        out[0] = channel(2);
        out[1] = channel(1);
        out[2] = channel(0);
        out[3] = uint8_t(alpha);
    }

    void sample(double x, double y, uint8_t *out) const {
        x = std::clamp(x, 0.0, double(image_->width - 1));
        y = std::clamp(y, 0.0, double(image_->height - 1));
        const int left = int(x), top = int(y);
        const int right = std::min(left + 1, image_->width - 1), bottom = std::min(top + 1, image_->height - 1);
        uint8_t corner[4][4];
        copy(left, top, corner[0]);
        copy(right, top, corner[1]);
        copy(left, bottom, corner[2]);
        copy(right, bottom, corner[3]);
        const double u = x - left, v = y - top;
        for (int index = 0; index < 4; ++index) {
            const double above = corner[0][index] * (1 - u) + corner[1][index] * u;
            const double below = corner[2][index] * (1 - u) + corner[3][index] * u;
            out[index] = uint8_t(std::lround(above * (1 - v) + below * v));
        }
    }

    os_services::ImagePtr image_;
};
} // namespace

std::shared_ptr<const Image> toImage(const os_services::ImagePtr &image, double scale) {
    if (!image || image->width <= 0 || image->height <= 0 ||
        image->pixels.size() < size_t(image->width) * size_t(image->height) * 4) {
        return nullptr;
    }
    return Image::fromSource(std::make_shared<RgbaSource>(image), scale);
}

bool isMonochrome(const os_services::RgbaImage &image) {
    int low = 255, high = 0;
    bool any = false;
    for (size_t index = 0; index + 3 < image.pixels.size(); index += 4) {
        const uint8_t *pixel = &image.pixels[index];
        const int alpha = pixel[3];
        if (alpha < 128) {
            continue; // the edges say little about the color
        }
        any = true;
        for (int channel = 0; channel < 3; ++channel) {
            const int value = image.premultiplied ? std::min(255, pixel[channel] * 255 / alpha) : pixel[channel];
            low = std::min(low, value);
            high = std::max(high, value);
        }
    }
    return any && high - low <= 28;
}

std::shared_ptr<const Image> toGlyph(const os_services::ImagePtr &image, double scale) {
    auto picture = toImage(image, scale);
    return picture && isMonochrome(*image) ? picture->withRenderingMode(ImageRenderingMode::AlwaysTemplate) : picture;
}

bool rasterizeForTest(
    const os_services::ImagePtr &image, size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels
) {
    return RgbaSource(image).rasterize(width, height, contentSize, pixels);
}

std::shared_ptr<const Image> symbol(const std::string &name, double points, ImageSymbolWeight weight) {
    auto configuration = ImageSymbolConfiguration::withPointSize(points, weight);
    configuration.displayScale = displayScale();
    return Image::systemNamed(name, configuration);
}

// ---- Colors ----

namespace color {
namespace {
bool isLight(const TraitCollection &traits) {
    return traits.userInterfaceStyle != UserInterfaceStyle::Dark;
}
Color hex(uint32_t rgb, float alpha = 1) {
    return Color(float(rgb >> 16 & 255) / 255, float(rgb >> 8 & 255) / 255, float(rgb & 255) / 255, alpha);
}
Color dynamic(Color (*pick)(bool)) {
    return Color::dynamic([pick](const TraitCollection &traits) { return pick(isLight(traits)); });
}
} // namespace
// Every ink here has 4.5:1 and more on every fill it is used on, with white behind the glass in the dark and black
// behind it in the light. The veils are what that takes: the glass alone only dims.
#define OS_SHELL_BAR_COLOR(name, expression)                                                                 \
    const Color &name() {                                                                                    \
        static const Color value = dynamic(expression);                                                      \
        return value;                                                                                        \
    }
OS_SHELL_BAR_COLOR(ink, [](bool light) { return light ? hex(0x0e131f) : hex(0xf8faff); })
OS_SHELL_BAR_COLOR(secondary, [](bool light) { return light ? hex(0x232b3d) : hex(0xe6eefa); })
OS_SHELL_BAR_COLOR(muted, [](bool light) { return light ? hex(0x313a4f) : hex(0xd4ddf0); })
OS_SHELL_BAR_COLOR(subtle, [](bool light) { return light ? hex(0x162240, 0.075f) : hex(0xdce8ff, 0.11f); })
OS_SHELL_BAR_COLOR(hover, [](bool light) { return light ? hex(0x162240, 0.115f) : hex(0xdce8ff, 0.17f); })
OS_SHELL_BAR_COLOR(pressed, [](bool light) { return light ? hex(0x162240, 0.16f) : hex(0xdce8ff, 0.22f); })
OS_SHELL_BAR_COLOR(hairline, [](bool light) { return light ? hex(0x162240, 0.14f) : hex(0xdce8ff, 0.16f); })
OS_SHELL_BAR_COLOR(lensRim, [](bool light) { return light ? hex(0x162240, 0.12f) : hex(0xe8f1ff, 0.24f); })
OS_SHELL_BAR_COLOR(accent, [](bool light) { return light ? hex(0x2b6cf6) : hex(0x4f8bff); })
OS_SHELL_BAR_COLOR(accentFill, [](bool) { return hex(0x2b6cf6); })
OS_SHELL_BAR_COLOR(accentSoft, [](bool light) { return light ? hex(0x2b6cf6, 0.18f) : hex(0x4f8bff, 0.30f); })
OS_SHELL_BAR_COLOR(accentRim, [](bool light) { return light ? hex(0x2b6cf6, 0.36f) : hex(0x4f8bff, 0.52f); })
OS_SHELL_BAR_COLOR(accentInk, [](bool light) { return light ? hex(0x102a6e) : hex(0xf8faff); })
OS_SHELL_BAR_COLOR(slate, [](bool light) { return light ? hex(0x3f4a63) : hex(0xb5c4df); })
OS_SHELL_BAR_COLOR(emptyDot, [](bool light) { return light ? hex(0x333f59, 0.48f) : hex(0xc4d3ee, 0.52f); })
OS_SHELL_BAR_COLOR(cardSurface, [](bool light) { return light ? hex(0xffffff, 0.62f) : hex(0x161e30, 0.60f); })
OS_SHELL_BAR_COLOR(cardHover, [](bool light) { return light ? hex(0xffffff, 0.80f) : hex(0x1f2a42, 0.72f); })
OS_SHELL_BAR_COLOR(cardSelected, [](bool light) { return light ? hex(0xeaf1ff, 0.86f) : hex(0x182848, 0.76f); })
OS_SHELL_BAR_COLOR(veil, [](bool light) { return light ? hex(0xf6f9ff, 0.22f) : hex(0x0b1020, 0.24f); })
OS_SHELL_BAR_COLOR(green, [](bool light) { return light ? hex(0x059669) : hex(0x34d399); })
OS_SHELL_BAR_COLOR(amber, [](bool light) { return light ? hex(0xd97706) : hex(0xfbbf24); })
OS_SHELL_BAR_COLOR(amberSoft, [](bool light) { return light ? hex(0xd97706, 0.20f) : hex(0xfbbf24, 0.28f); })
OS_SHELL_BAR_COLOR(amberRim, [](bool light) { return light ? hex(0xd97706, 0.36f) : hex(0xfbbf24, 0.46f); })
OS_SHELL_BAR_COLOR(red, [](bool light) { return light ? hex(0xe11d48) : hex(0xfb7185); })
OS_SHELL_BAR_COLOR(redSoft, [](bool light) { return light ? hex(0xe11d48, 0.18f) : hex(0xfb7185, 0.28f); })
OS_SHELL_BAR_COLOR(redRim, [](bool light) { return light ? hex(0xe11d48, 0.34f) : hex(0xfb7185, 0.46f); })
OS_SHELL_BAR_COLOR(redFill, [](bool) { return hex(0xe11d48); })
// The clear end of a fade has the other end's hue, or the fade passes through gray
OS_SHELL_BAR_COLOR(clear, [](bool light) { return light ? hex(0x162240, 0) : hex(0xdce8ff, 0); })
OS_SHELL_BAR_COLOR(floating, [](bool light) { return light ? hex(0xeef2fa, 0.94f) : hex(0x171e2f, 0.88f); })
OS_SHELL_BAR_COLOR(sheetVeil, [](bool light) { return light ? hex(0xf3f7ff, 0.50f) : hex(0x0a0f1d, 0.54f); })
OS_SHELL_BAR_COLOR(sheetWell, [](bool light) { return light ? hex(0x162240, 0.085f) : hex(0x050811, 0.32f); })
#undef OS_SHELL_BAR_COLOR
const Color &onAccent() {
    static const Color value = Color::white();
    return value;
}
} // namespace color

double displayScale() {
    const auto scale = Application::baseFallbackTraitCollection().displayScale;
    return scale > 0 ? double(scale) : 1;
}

double snap(double value) {
    const double scale = displayScale();
    return std::round(value * scale) / scale;
}

double snapUp(double value) {
    const double scale = displayScale();
    return std::ceil(value * scale - 1e-6) / scale;
}

// ---- Views ----

std::shared_ptr<Label> label(
    const std::string &text, double points, FontWeight weight, const Color &color, TextAlignment alignment
) {
    auto view = std::make_shared<Label>();
    view->setText(text);
    view->setFont(Font::systemFont(points, weight));
    view->setTextColor(color);
    view->setTextAlignment(alignment);
    view->setUserInteractionEnabled(false);
    return view;
}

void setText(Label &label, const std::string &text) {
    if (label.text() != text) {
        label.setText(text);
    }
}

double textWidth(const Label &label) {
    return label.text().empty() ? 0 : snapUp(label.intrinsicContentSize().width);
}

SteadyLabel::SteadyLabel(double points, FontWeight weight, const Color &color, TextAlignment alignment)
    : points_(points), weight_(weight), color_(color), alignment_(alignment) {
    setUserInteractionEnabled(false);
}

std::shared_ptr<SteadyLabel> SteadyLabel::create(double points, FontWeight weight, const Color &color, TextAlignment alignment) {
    return std::make_shared<SteadyLabel>(points, weight, color, alignment);
}

double SteadyLabel::advance(const std::string &run) const {
    if (scale_ != displayScale()) {
        scale_ = displayScale();
        advances_.clear();
        cell_ = 0;
    }
    for (const auto &[text, width] : advances_) {
        if (text == run) {
            return width;
        }
    }
    // Between two digits, or the spaces at its ends would not count
    const auto wide = [this](const std::string &text) { return label(text, points_, weight_, color_)->intrinsicContentSize().width; };
    const double width = run == " " ? wide("0 0") - wide("00") : wide(run);
    advances_.emplace_back(run, width);
    return width;
}

std::vector<SteadyLabel::Part> SteadyLabel::split(const std::string &text, double &width) const {
    advance("0"); // forgets what was measured at another scale
    if (cell_ == 0) {
        for (char digit = '0'; digit <= '9'; ++digit) {
            cell_ = std::max(cell_, snap(advance(std::string(1, digit))));
        }
    }
    std::vector<Part> parts;
    const auto kind = [](char c) { return c == ' ' ? 0 : c >= '0' && c <= '9' ? 1 : 2; };
    double x = 0;
    for (size_t from = 0; from < text.size();) {
        size_t to = from + 1;
        while (kind(text[from]) == 2 && to < text.size() && kind(text[to]) == 2) {
            ++to;
        }
        Part part{text.substr(from, to - from), x, 0, kind(text[from]) == 1};
        part.width = part.digit ? cell_ : advance(part.text);
        x += part.width;
        if (kind(text[from]) != 0) {
            parts.push_back(std::move(part));
        }
        from = to;
    }
    width = snapUp(x);
    return parts;
}

double SteadyLabel::measure(const std::string &text) const {
    double width = 0;
    split(text, width);
    return width;
}

void SteadyLabel::rebuild() {
    parts_ = split(text_, width_);
    while (labels_.size() < parts_.size()) {
        labels_.push_back(label("", points_, weight_, color_));
        addSubview(labels_.back());
    }
    for (size_t index = 0; index < labels_.size(); ++index) {
        ui::setText(*labels_[index], index < parts_.size() ? parts_[index].text : "");
    }
    setNeedsLayout();
}

void SteadyLabel::setText(const std::string &text) {
    if (text_ != text) {
        text_ = text;
        rebuild();
    }
}

void SteadyLabel::setFont(double points, FontWeight weight) {
    if (points_ == points && weight_ == weight) {
        return;
    }
    points_ = points;
    weight_ = weight;
    scale_ = 0;
    for (const auto &part : labels_) {
        part->setFont(Font::systemFont(points, weight));
    }
    rebuild();
}

void SteadyLabel::setAlignment(TextAlignment alignment) {
    if (std::exchange(alignment_, alignment) != alignment) {
        setNeedsLayout();
    }
}

void SteadyLabel::setTextColor(const Color &color) {
    if (color_ == color) {
        return;
    }
    color_ = color;
    for (const auto &part : labels_) {
        part->setTextColor(color);
    }
}

void SteadyLabel::layoutSubviews() {
    View::layoutSubviews();
    if (scale_ != displayScale()) {
        parts_ = split(text_, width_);
    }
    const auto size = bounds().size;
    const double free = size.width - width_, from = alignment_ == TextAlignment::Center ? free / 2 : alignment_ == TextAlignment::Right ? free : 0;
    // Each at its place at once: a digit that glides there would jitter
    View::performWithoutAnimation([&] {
        for (size_t index = 0; index < parts_.size(); ++index) {
            const double wide = snapUp(advance(parts_[index].text)); // centered on its place, whatever that is wide
            place(*labels_[index], {snap(from + parts_[index].x + (parts_[index].width - wide) / 2), 0, wide, size.height});
        }
    });
}

void place(View &view, const RectD &frame) {
    const auto size = view.bounds().size;
    const auto center = view.center();
    if (size.width != frame.width || size.height != frame.height) {
        view.setBounds({0, 0, frame.width, frame.height});
    }
    const ipr::Point wanted{frame.x + frame.width / 2, frame.y + frame.height / 2};
    if (center.x != wanted.x || center.y != wanted.y) {
        view.setCenter(wanted);
    }
}

void setRadius(View &view, double radius, bool circle) {
    view.layer()->setCornerRadius(radius);
    view.layer()->setCornerCurve(circle ? ipr::CornerCurve::Circular : ipr::CornerCurve::Continuous);
}

std::shared_ptr<View> plate(double radius, const Color &color, bool circle) {
    auto view = std::make_shared<View>();
    view->setBackgroundColor(color);
    setRadius(*view, radius, circle);
    view->setUserInteractionEnabled(false);
    return view;
}

std::shared_ptr<View> veil(double radius, bool circle) {
    return plate(radius - kGlassRim, color::veil(), circle);
}

void placeVeil(View &veil, double width, double height) {
    place(veil, {kGlassRim, kGlassRim, width - 2 * kGlassRim, height - 2 * kGlassRim});
}

std::shared_ptr<VisualEffectView> glass(double radius, bool circle, GlassEffectStyle style) {
    auto view = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(style));
    view->setCornerRadius(radius, !circle);
    return view;
}

IconView::IconView() : image_(std::make_shared<ImageView>()) {
    setUserInteractionEnabled(false);
    image_->setTintColor(color::ink());
}

std::shared_ptr<IconView> IconView::create() {
    auto view = std::make_shared<IconView>();
    view->addSubview(view->image_); // a view can only take subviews once a shared_ptr owns it
    return view;
}

void IconView::setSymbol(const std::string &name, double points, ImageSymbolWeight weight) {
    if (symbol_ == name && points_ == points && !picture_) {
        return;
    }
    symbol_ = name;
    points_ = points;
    picture_ = false;
    image_->setContentGravity(ipr::ContentGravity::Center);
    image_->setImage(symbol(name, points, weight));
    setNeedsLayout();
}

void IconView::setPicture(std::shared_ptr<const Image> image) {
    picture_ = true;
    symbol_.clear();
    image_->setContentGravity(ipr::ContentGravity::ResizeAspect);
    image_->setImage(std::move(image));
    setNeedsLayout();
}

void IconView::setTint(const Color &color) {
    image_->setTintColor(color);
}

void IconView::layoutSubviews() {
    View::layoutSubviews();
    const auto size = bounds().size;
    if (picture_ || !image_->image()) {
        image_->setFrame({0, 0, size.width, size.height});
        return;
    }
    const auto drawn = image_->image()->size();
    image_->setFrame({snap((size.width - drawn.width) / 2), snap((size.height - drawn.height) / 2), drawn.width, drawn.height});
}

OutlineView::OutlineView(double radius, double width) : radius_(radius), width_(width) {
    setUserInteractionEnabled(false);
    shape_->setFills(false);
    shape_->setStroke(ipr::path::StrokeStyle{.width = width});
    layer()->addSublayer(shape_);
}

void OutlineView::setColor(const Color &color) {
    color_ = color;
    shape_->setStrokeColor(color.components(traitCollection()));
}

void OutlineView::setRadius(double radius) {
    if (radius_ != radius) {
        radius_ = radius;
        rebuildPath();
    }
}

void OutlineView::traitCollectionDidChange(const TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    shape_->setStrokeColor(color_.components(traitCollection()));
}

void OutlineView::rebuildPath() {
    const auto size = bounds().size;
    if (size.width <= 0 || size.height <= 0) {
        return;
    }
    if (pathSize_ == size && pathRadius_ == radius_) {
        return;
    }
    pathSize_ = size;
    pathRadius_ = radius_;
    shape_->setFrame({0, 0, size.width, size.height});
    const double inset = width_ / 2;
    const double w = std::max(0.0, size.width - width_);
    const double h = std::max(0.0, size.height - width_);
    const double r = std::clamp(radius_ - inset, 0.0, std::min(w, h) / 2);
    shape_->setPath(ipr::Path::roundedRectangle({inset, inset, w, h}, r).data());
}

void OutlineView::layoutSubviews() {
    View::layoutSubviews();
    rebuildPath();
}

ShadowView::ShadowView() {
    setUserInteractionEnabled(false);
    layer()->setShadowPathIsBounds(true);
    layer()->setPunchoutShadow(true);
}

std::shared_ptr<ShadowView> ShadowView::create(double radius, bool circle) {
    auto view = std::make_shared<ShadowView>();
    view->setRadius(radius, circle);
    view->updateShadow(); // a view only knows its traits once a shared_ptr owns it
    return view;
}

void ShadowView::setRadius(double radius, bool circle) {
    ui::setRadius(*this, radius, circle);
}

void ShadowView::updateShadow() {
    const bool light = traitCollection().userInterfaceStyle != UserInterfaceStyle::Dark;
    layer()->setShadowColor(light ? ipr::Color{0.08f, 0.12f, 0.24f, 1} : ipr::Color{0.02f, 0.03f, 0.07f, 1});
    layer()->setShadowOpacity(light ? 0.13f : 0.36f);
    layer()->setShadowRadius(10);
    layer()->setShadowOffset({0, 4});
}

void ShadowView::traitCollectionDidChange(const TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    updateShadow();
}

LensView::LensView(Look look)
    : look_(look), body_(std::make_shared<View>()), rim_(std::make_shared<OutlineView>(0, 1.0)) {
    setUserInteractionEnabled(false);
}

std::shared_ptr<LensView> LensView::create(Look look) {
    auto view = std::make_shared<LensView>(look);
    view->addSubview(view->body_);
    view->addSubview(view->rim_);
    view->setAlpha(0);
    view->updateLook();
    return view;
}

void LensView::setLook(Look look) {
    if (std::exchange(look_, look) != look) {
        updateLook();
    }
}

void LensView::updateLook() {
    body_->setBackgroundColor(look_ == Look::Hover    ? color::subtle()
                              : look_ == Look::Focus  ? color::hover()
                              : look_ == Look::Accent ? color::accentSoft()
                              : look_ == Look::Danger ? color::redSoft()
                                                      : color::accent());
    if (look_ == Look::Mark) {
        rim_->setAlpha(0);
    } else {
        rim_->setAlpha(1);
        rim_->setColor(look_ == Look::Accent   ? color::accentRim()
                       : look_ == Look::Danger ? color::redRim()
                                               : color::lensRim());
    }
}

void LensView::moveTo(const RectD &frame, double radius) {
    target_ = frame;
    const ipr::Rect area{0, 0, frame.width, frame.height};
    setBounds(area);
    setCenter({frame.x + frame.width / 2, frame.y + frame.height / 2});
    body_->setBounds(area);
    body_->setCenter({frame.width / 2, frame.height / 2});
    rim_->setBounds(area);
    rim_->setCenter({frame.width / 2, frame.height / 2});
    rim_->setRadius(radius);
    if (radius_ != radius) {
        setRadius(*body_, radius, radius >= capsule(frame.width, frame.height));
    }
    radius_ = radius;
}

void LensView::showAt(const RectD &frame, double radius, bool animated) {
    const auto move = [&] { moveTo(frame, radius); };
    const bool fresh = !std::exchange(shown_, true);
    if (!animated) {
        View::performWithoutAnimation([&] {
            move();
            setAlpha(1);
            setTransform(ipr::Transform3D::identity);
        });
        return;
    }
    if (fresh) {
        View::performWithoutAnimation([&] {
            move();
            setTransform(ipr::Transform3D::scale(0.96, 0.96));
        });
        easeOut(0.12, [this] {
            setAlpha(1);
            setTransform(ipr::Transform3D::identity);
        });
        return;
    }
    if (target_ != frame || radius_ != radius) {
        easeOut(kLens, move);
    }
}

void LensView::dismiss(bool animated) {
    if (!std::exchange(shown_, false)) {
        return;
    }
    const auto leave = [this] { setAlpha(0); };
    animated ? easeOut(0.12, leave) : View::performWithoutAnimation(leave);
}

void LensView::setPressed(bool pressed) {
    if (std::exchange(pressed_, pressed) == pressed) {
        return;
    }
    easeOut(kPress, [&] { setTransform(pressed ? ipr::Transform3D::scale(kPressScale, kPressScale) : ipr::Transform3D::identity); });
}

// ---- Input ----

Button buttonOf(const Event &event) {
    const auto mask = static_cast<uint64_t>(event.buttonMask());
    return mask & 2 ? Button::Right : mask & 4 ? Button::Middle : Button::Left;
}

namespace {
bool isInside(const View &view, const Touches &touches) {
    if (touches.empty()) {
        return false;
    }
    const auto self = std::const_pointer_cast<View>(view.shared_from_this());
    const auto at = touches.front()->locationInView(self);
    const auto size = view.bounds().size;
    // Lenient, because targets on the bar reach past it to the edge of the screen
    constexpr double kSlop = 14;
    return at && at->x >= -kSlop && at->y >= -kSlop && at->x <= size.width + kSlop && at->y <= size.height + kSlop;
}
} // namespace

Pressable::Pressable(double radius)
    : backing_(plate(radius, color::clear())), content_(std::make_shared<View>()), resting_(color::clear()),
      hover_(color::hover()) {
    content_->setUserInteractionEnabled(false);
}

void Pressable::attach() {
    insertSubview(backing_, 0);
    insertSubview(content_, 1);
    const auto self = std::static_pointer_cast<Pressable>(shared_from_this());
    auto hover = std::make_shared<HoverGestureRecognizer>();
    hover->addTarget(self, &Pressable::hoverChanged);
    addGestureRecognizer(hover);
    auto wheel = std::make_shared<PanGestureRecognizer>();
    wheel->setAllowedScrollTypesMask(ScrollTypeMask::All);
    // The wheel only: a press is the view's own
    wheel->setShouldReceive([](const PointerEvent &) { return false; });
    wheel->setShouldBegin([weak = std::weak_ptr<Pressable>(self)] {
        const auto view = weak.lock();
        return view && view->onScroll;
    });
    wheel->addTarget(self, &Pressable::scrolled);
    addGestureRecognizer(wheel);
}

void Pressable::setBackingFrame(std::optional<ipr::Rect> frame) {
    if (backingFrame_ != frame) {
        backingFrame_ = frame;
        setNeedsLayout();
    }
}

void Pressable::setResting(const Color &color) {
    if (!(resting_ == color)) {
        resting_ = color;
        updateColor(false);
    }
}

void Pressable::setHoverColor(const Color &color) {
    hover_ = color;
}

void Pressable::setEngaged(bool engaged) {
    if (std::exchange(engaged_, engaged) != engaged) {
        updateColor(true);
    }
}

void Pressable::setLensed(bool lensed) {
    if (std::exchange(lensed_, lensed) != lensed) {
        updateColor(false);
    }
}

RectD Pressable::litFrame() const {
    const auto lit = backingFrame_.value_or(ipr::Rect{0, 0, target_.width, target_.height});
    return {target_.x + lit.origin.x, target_.y + lit.origin.y, lit.size.width, lit.size.height};
}

void Pressable::moveTo(const RectD &frame) {
    target_ = frame;
    place(*this, frame);
}

void Pressable::setEnabled(bool enabled) {
    if (std::exchange(enabled_, enabled) != enabled) {
        setAlpha(enabled ? 1 : 0.4);
        updateColor(false);
    }
}

void Pressable::layoutSubviews() {
    View::layoutSubviews();
    const auto size = bounds().size;
    const auto lit = backingFrame_.value_or(ipr::Rect{0, 0, size.width, size.height});
    // By bounds and center: a view that is scaled, as while it is pressed, refuses a frame
    place(*backing_, {lit.origin.x, lit.origin.y, lit.size.width, lit.size.height});
    place(*content_, {0, 0, size.width, size.height});
}

void Pressable::hoverChanged(HoverGestureRecognizer &recognizer) {
    const auto state = recognizer.state();
    const bool inside = state == GestureState::Began || state == GestureState::Changed;
    if (std::exchange(hovered_, inside) == inside) {
        return;
    }
    updateColor(true);
    appearanceDidChange();
    if (onHover) {
        onHover(inside);
    }
}

void Pressable::scrolled(PanGestureRecognizer &recognizer) {
    // LinuxHost moves content three lines for one notch of a wheel
    constexpr double kNotch = 52.5;
    const auto state = recognizer.state();
    const auto moved = recognizer.translationInView(shared_from_this());
    if (!moved || state == GestureState::Cancelled || state == GestureState::Failed) {
        scrolled_ = 0;
        return;
    }
    const double total = std::abs(moved->y) >= std::abs(moved->x) ? moved->y : moved->x;
    const int steps = int(std::trunc((total - scrolled_) / kNotch * 1.001));
    if (steps != 0 && onScroll) {
        scrolled_ += steps * kNotch;
        onScroll(steps);
    }
    if (state == GestureState::Ended) {
        scrolled_ = 0;
    }
}

void Pressable::setPressed(bool pressed) {
    if (std::exchange(pressed_, pressed) == pressed) {
        return;
    }
    updateColor(true);
    easeOut(kPress, [&] {
        const auto transform = pressed ? ipr::Transform3D::scale(kPressScale, kPressScale) : ipr::Transform3D::identity;
        content_->setTransform(transform);
        backing_->setTransform(transform);
    });
    if (onPress) {
        onPress(pressed);
    }
}

void Pressable::updateColor(bool animated) {
    const Color &next = !enabled_ || lensed_ ? resting_
                        : pressed_  ? color::pressed()
                        : hovered_  ? hover_
                        : engaged_  ? color::hover()
                                    : resting_;
    if (backing_->backgroundColor() == next) {
        return;
    }
    if (animated) {
        easeOut(0.12, [&] { backing_->setBackgroundColor(next); });
    } else {
        View::performWithoutAnimation([&] { backing_->setBackgroundColor(next); });
    }
}

void Pressable::touchesBegan(const Touches &, const Event &event) {
    if (!enabled_) {
        return;
    }
    button_ = buttonOf(event);
    tracking_ = true;
    setPressed(true);
}

void Pressable::touchesMoved(const Touches &touches, const Event &) {
    if (tracking_) {
        setPressed(isInside(*this, touches));
    }
}

void Pressable::touchesEnded(const Touches &touches, const Event &) {
    if (!std::exchange(tracking_, false)) {
        return;
    }
    setPressed(false);
    if (isInside(*this, touches) && onTap) {
        const auto tap = onTap; // it may replace the view
        tap(button_);
    }
}

void Pressable::touchesCancelled(const Touches &, const Event &) {
    tracking_ = false;
    setPressed(false);
}

std::shared_ptr<RootView> RootView::create() {
    auto view = std::make_shared<RootView>();
    auto hover = std::make_shared<HoverGestureRecognizer>();
    hover->addTarget(view, &RootView::hoverChanged);
    view->addGestureRecognizer(hover);
    return view;
}

std::shared_ptr<View> RootView::hitTest(ipr::Point point) {
    return View::hitTest(reach ? reach(point) : point);
}

void RootView::touchesBegan(const Touches &, const Event &event) {
    button_ = buttonOf(event);
}

void RootView::touchesEnded(const Touches &touches, const Event &) {
    if (touches.empty() || !onBackgroundTap) {
        return;
    }
    if (const auto at = touches.front()->locationInView(shared_from_this())) {
        onBackgroundTap(button_, {at->x, at->y});
    }
}

void RootView::hoverChanged(HoverGestureRecognizer &recognizer) {
    const auto state = recognizer.state();
    const bool inside = state == GestureState::Began || state == GestureState::Changed;
    if (state != GestureState::Changed && onPointerInside) {
        onPointerInside(inside);
    }
    if (inside && onPointerMove) {
        if (const auto at = recognizer.locationInView(shared_from_this())) {
            onPointerMove({at->x, at->y});
        }
    }
}

void RootView::layoutSubviews() {
    View::layoutSubviews();
    if (onLayout) {
        onLayout();
    }
}

// ---- Panels ----

namespace {
constexpr int kEnterLooks = 60; // 4 ms apart
}

Overlay::Overlay(ShellContext &context, const char *nameSpace)
    : context_(context), nameSpace_(nameSpace), later_(context.app.loop()),
      hideTimer_(context.app.loop(), [this] { hide(); }), afterTimer_(context.app.loop(), [this] {
          if (const auto after = std::exchange(after_, nullptr)) {
              after();
          }
      }), trimTimer_(context.app.loop(), [this] { trimWhenSettled(); }),
      enterTimer_(context.app.loop(), [this] { enterWhenSeen(); }) {}

Overlay::~Overlay() = default;

const std::shared_ptr<RootView> &Overlay::root() {
    if (!root_) {
        root_ = RootView::create();
    }
    return root_;
}

void Overlay::ensureHost() {
    if (host_) {
        return;
    }
    const auto rootView = root();
    host_ = LinuxHost::createPanel(
        context_.app,
        {.nameSpace = nameSpace_,
         .output = output_,
         .layer = wayland::Layer::Overlay,
         .anchors = wayland::AnchorTop | wayland::AnchorBottom | wayland::AnchorLeft | wayland::AnchorRight,
         .size = {},
         .exclusiveZone = -1,
         .margins = {},
         .keyboard = wayland::KeyboardInteractivity::Exclusive},
        context_.makeBackend(),
        [rootView] { return controllerFor(rootView); }
    );
    enableHover(*host_);
    host_->setAppearance(appearance_.value_or(context_.uiStyle()));
    host_->setAdaptiveAppearance(true);
    if (keyHandler_) {
        host_->setKeyHandler(keyHandler_);
    }
    std::erase_if(glassProfiles_, [this](const auto &entry) {
        const auto view = entry.first.lock();
        if (!view) {
            return true;
        }
        host_->setGlassProfile(view, entry.second);
        return false;
    });
    host_->setClosedHandler([this] { later_.run([this] { hide(); }); });
}

LinuxHost &Overlay::host() {
    ensureHost();
    return *host_;
}

void Overlay::setAppearance(UserInterfaceStyle style) {
    appearance_ = style;
    if (host_) {
        host_->setAppearance(style);
    }
}

void Overlay::setKeyHandler(std::function<bool(const wayland::KeyInput &)> handler) {
    keyHandler_ = std::move(handler);
    if (host_) {
        host_->setKeyHandler(keyHandler_);
    }
}

void Overlay::setGlassProfile(std::weak_ptr<VisualEffectView> view, wayland::GlassProfile profile) {
    const auto locked = view.lock();
    if (!locked) {
        return;
    }
    for (auto &entry : glassProfiles_) {
        if (entry.first.lock() == locked) {
            entry.second = profile;
            if (host_) {
                host_->setGlassProfile(locked, profile);
            }
            return;
        }
    }
    glassProfiles_.emplace_back(std::move(view), profile);
    if (host_) {
        host_->setGlassProfile(locked, profile);
    }
}

void Overlay::open(const std::string &output, double duration, std::function<void()> enter) {
    // Reopened while it fades out: the last choice still counts
    afterTimer_.stop();
    if (const auto after = std::exchange(after_, nullptr)) {
        after();
    }
    const bool up = open_ || hideTimer_.isActive();
    hideTimer_.stop();
    trimTimer_.stop();
    open_ = true;
    const bool outputChanged = output != output_;
    output_ = output;
    const bool freshHost = !host_;
    ensureHost();
    if (outputChanged && !freshHost) {
        auto config = host_->surface().layerConfig();
        config.output = output_;
        host_->surface().setLayerConfig(std::move(config));
    }
    enter_ = std::move(enter);
    enterDuration_ = duration;
    enterLooks_ = up ? kEnterLooks : 0;
    framesBefore_ = host_->surface().stats().presents;
    host_->show();
    enterWhenSeen();
}

// An ease-out has most of its way behind it after a few frames, and a surface that has only just been asked for may take
// longer than that to come up: what it brings in would pop. So it starts once the first frame has been handed over,
// or without one after a quarter of a second.
void Overlay::enterWhenSeen() {
    if (host_->surface().stats().presents == framesBefore_ && enterLooks_++ < kEnterLooks) {
        enterTimer_.start(std::chrono::milliseconds(4));
        return;
    }
    easeOut(enterDuration_, std::exchange(enter_, nullptr));
    if (trimAfterEnter_) {
        trimTimer_.start(std::chrono::microseconds(int64_t(enterDuration_ * 1e6)) + std::chrono::milliseconds(80));
    }
}

void Overlay::trimWhenSettled() {
    if (!open_ || !host_) {
        return;
    }
    if (host_->windowScene()->hasPendingUpdates() || !host_->surface().isMapped()) {
        trimTimer_.start(std::chrono::milliseconds(80));
        return;
    }
    if (auto *backend = dynamic_cast<wayland::IprVulkanSurfaceBackend *>(&host_->surface().output())) {
        backend->vulkanRenderer().releaseTransientResources();
    }
}

void Overlay::close(double duration, std::function<void()> leave, std::function<void()> after) {
    if (!open_) {
        return;
    }
    open_ = false;
    trimTimer_.stop();
    enterTimer_.stop();
    after_ = std::move(after);
    easeOut(duration, leave);
    // A timer and not the animation's end, which never comes while the output is off
    hideTimer_.start(std::chrono::microseconds(int64_t(duration * 1e6)) + std::chrono::milliseconds(20));
}

void Overlay::closeNow() {
    open_ = false;
    after_ = nullptr;
    trimTimer_.stop();
    enterTimer_.stop();
    afterTimer_.stop();
    if (!host_ && !hideTimer_.isActive()) {
        return;
    }
    hide();
}

void Overlay::hide() {
    hideTimer_.stop();
    trimTimer_.stop();
    enterTimer_.stop();
    open_ = false;
    if (onWillHide) {
        onWillHide();
    }
    if (host_) {
        host_->hide();
    }
    if (onHidden) {
        onHidden();
    }
    if (after_) {
        afterTimer_.start(std::chrono::milliseconds(20));
    }
}

wayland::OutputInfo outputInfo(const wayland::WaylandApp &app, const std::string &name) {
    const auto outputs = app.outputs();
    const auto found = std::ranges::find(outputs, name, &wayland::OutputInfo::name);
    if (found != outputs.end()) {
        return *found;
    }
    if (!outputs.empty()) {
        return outputs.front();
    }
    wayland::OutputInfo none;
    none.size = {1280, 800};
    return none;
}

std::string focusedOutput(const ShellContext &context) {
    if (context.services.hypr) {
        for (const auto &monitor : context.services.hypr->monitors()) {
            if (monitor.focused) {
                return monitor.name;
            }
        }
    }
    return {};
}

std::shared_ptr<const Image> appPicture(const ShellContext &context, std::string_view windowClass, double points) {
    auto *apps = context.services.apps;
    const auto *app = apps ? apps->forWindowClass(windowClass) : nullptr;
    return app ? toImage(apps->icon(*app, int(std::lround(points * displayScale()))), displayScale()) : nullptr;
}

// WindowScene::dispatchHover drops hovering unless UiUi draws the pointer, which the Linux host leaves to
// the compositor. Turned on for the scene alone, hovering arrives and the system's cursor stays; the
// pointer UiUi would draw besides it is made now and hidden for good.
void enableHover(LinuxHost &host) {
    host.windowScene()->setDrawsPointer(true);
    const auto &window = host.contentWindow();
    HoverFrame frame;
    frame.location = {-1, -1};
    window->eventDispatcher()->dispatchHover(frame);
    for (const auto &view : window->subviews()) {
        if (view->layer()->name() == "DrawnPointerView") {
            view->setHidden(true);
        }
    }
    frame.exited = true;
    window->eventDispatcher()->dispatchHover(frame);
}

std::shared_ptr<ViewController> controllerFor(std::shared_ptr<View> view) {
    auto controller = std::make_shared<ViewController>();
    controller->setView(std::move(view));
    return controller;
}

} // namespace os_shell::bar::ui
