#include "onjeom.hpp"

#include "Scene/ImageContent.h"
#include "UiUi/Text/StringLayout/StringLayout.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace os_lock {
namespace {

double pixelScale(const uiui::View &view) {
    return std::max(1., view.traitCollection().displayScale);
}
bool isLight(const uiui::View &view) {
    return view.traitCollection().userInterfaceStyle != uiui::UserInterfaceStyle::Dark;
}

// Coverage of another picture, grown by one pixel, with room around it for that. Painted when the renderer asks,
// on the thread text needs.
class SupportSource final : public ipr::ImageSource {
public:
    static constexpr size_t kRoom = 2;
    SupportSource(std::shared_ptr<const ipr::ImageSource> picture, uiui::Color color)
        : picture_(std::move(picture)), color_(color.components()) {}

    ipr::Size pixelSize() const override {
        const auto [w, h] = picture_->pixelSize();
        return {w + 2 * kRoom, h + 2 * kRoom};
    }
    bool rasterizesOnOwningThread() const override { return picture_->rasterizesOnOwningThread(); }
    bool rasterize(size_t width, size_t height, ipr::Size size, std::vector<uint8_t> &pixels) const override {
        const auto inner = picture_->pixelSize();
        const size_t w = size_t(inner.width), h = size_t(inner.height);
        std::vector<uint8_t> ink;
        if (size != pixelSize() || width < w + 2 * kRoom || height < h + 2 * kRoom) return false;
        if (!picture_->rasterize(w, h, inner, ink) || ink.size() < w * h * 4) return false;
        const auto coverage = [&](size_t x, size_t y, int dx, int dy) -> float {
            const size_t px = x - kRoom + size_t(dx), py = y - kRoom + size_t(dy); // wraps around when negative
            return px < w && py < h ? float(ink[(py * w + px) * 4 + 3]) : 0;
        };
        // A disc of one pixel: the diagonal neighbors are only partly in it
        constexpr float kDiagonal = .586f;
        pixels.assign(width * height * 4, 0);
        for (size_t y = 0; y < h + 2 * kRoom; ++y) {
            for (size_t x = 0; x < w + 2 * kRoom; ++x) {
                float grown = coverage(x, y, 0, 0);
                for (const auto &[dx, dy] : {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}}) grown = std::max(grown, coverage(x, y, dx, dy));
                for (const auto &[dx, dy] : {std::pair{-1, -1}, {1, -1}, {-1, 1}, {1, 1}}) grown = std::max(grown, kDiagonal * coverage(x, y, dx, dy));
                auto *out = &pixels[(y * width + x) * 4];
                out[0] = uint8_t(std::lround(grown * color_.blue));
                out[1] = uint8_t(std::lround(grown * color_.green));
                out[2] = uint8_t(std::lround(grown * color_.red));
                out[3] = uint8_t(std::lround(grown));
            }
        }
        return true;
    }

private:
    std::shared_ptr<const ipr::ImageSource> picture_;
    ipr::Color color_;
};

std::shared_ptr<uiui::ImageView> supportView() {
    auto view = std::make_shared<uiui::ImageView>();
    view->setUserInteractionEnabled(false);
    view->setShouldAdaptToMaterials(false);
    view->setContentGravity(ipr::ContentGravity::Center);
    return view;
}

} // namespace

uiui::Color tone(Role role) {
    return uiui::Color::dynamic([role](const uiui::TraitCollection &traits) {
        return role(traits.userInterfaceStyle != uiui::UserInterfaceStyle::Dark);
    });
}

uiui::Font typeface(double size, uiui::FontWeight weight) {
    const char *name = "Pretendard-Regular";
    if (weight == uiui::FontWeight::Medium) name = "Pretendard-Medium";
    if (weight == uiui::FontWeight::Semibold) name = "Pretendard-SemiBold";
    if (auto face = uiui::Font::named(name, size)) return *face;
    return uiui::Font::systemFont(size, weight);
}

InkExtent inkExtent(const std::string &text, const Type &type, double scale) {
    uiui::TextAttributes attributes;
    attributes.font = typeface(type);
    const auto layout = uiui::StringLayout::create(uiui::AttributedString(text, attributes), {});
    if (text.empty() || !layout) return {};
    constexpr double kRoom = 8;
    const ipr::Size canvas{std::ceil(layout->size().width) + 2 * kRoom, std::ceil(layout->size().height) + 2 * kRoom};
    const auto image = layout->image(canvas, scale, {kRoom, kRoom});
    if (!image) return {};
    const auto size = image->source()->pixelSize();
    const size_t width = size_t(size.width), height = size_t(size.height);
    std::vector<uint8_t> pixels;
    if (!image->source()->rasterize(width, height, size, pixels)) return {};
    size_t left = width, right = 0, top = height, bottom = 0;
    for (size_t y = 0; y < height; ++y) {
        for (size_t x = 0; x < width; ++x) {
            if (pixels[(y * width + x) * 4 + 3] < 128) continue;
            left = std::min(left, x), right = std::max(right, x + 1);
            top = std::min(top, y), bottom = std::max(bottom, y + 1);
        }
    }
    if (right <= left) return {};
    return {double(left) / scale - kRoom, double(right) / scale - kRoom, double(top) / scale - kRoom, double(bottom) / scale - kRoom};
}

std::shared_ptr<const uiui::Image> strokeSupport(const std::shared_ptr<const ipr::ImageSource> &picture, double scale,
                                                 uiui::Color color) {
    return picture ? uiui::Image::fromSource(std::make_shared<SupportSource>(picture, std::move(color)), scale) : nullptr;
}

std::shared_ptr<const uiui::Image> symbol(std::string_view name, double size, uiui::ImageSymbolWeight weight) {
    if (name.empty()) return nullptr;
    const auto image = uiui::Image::systemNamed(name, uiui::ImageSymbolConfiguration::withPointSize(size, weight));
    return image ? image->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : nullptr;
}

// ---- Caption ----

Caption::Caption(const Type &type, Role role, bool supported)
    : type_(type), supported_(supported), support_(supported ? supportView() : nullptr) {
    setUserInteractionEnabled(false);
    label_->setFont(typeface(type));
    label_->setTextColor(tone(role));
    label_->setTextAlignment(uiui::TextAlignment::Left);
    label_->setUserInteractionEnabled(false);
    label_->setShouldAdaptToMaterials(false);
}

void Caption::assemble() {
    if (support_) addSubview(support_);
    addSubview(label_);
}

void Caption::setText(std::string text) {
    if (label_->text() == text) return;
    label_->setText(std::move(text));
    setNeedsLayout();
}

void Caption::setRole(Role role) {
    label_->setTextColor(tone(role));
    setNeedsLayout();
}

double Caption::heightFor(double width) const {
    const double line = label_->font().lineHeight();
    const double lines = std::max(1., std::round(label_->sizeThatFits({width, 0}).height / line));
    return std::max(type_.line, lines * line);
}

void Caption::layoutSubviews() {
    const double scale = pixelScale(*this);
    if (label_->textAlignment() != uiui::TextAlignment::Left) {
        bearing_ = 0;
    } else if (measured_ != label_->text() || bearingScale_ != scale) {
        measured_ = label_->text();
        bearingScale_ = scale;
        bearing_ = std::round(inkExtent(measured_, type_, scale).left * scale) / scale;
    }
    const auto [w, h] = bounds().size;
    // As much wider as it is moved, so that nothing is cut off sooner
    const ipr::Rect frame{-bearing_, 0, w + std::max(0., bearing_), h};
    label_->setFrame(frame);
    if (!support_) return;
    label_->layoutIfNeeded();
    const auto content = label_->layer()->content();
    if (carried_ == content) return;
    carried_ = content;
    const auto *picture = dynamic_cast<const ipr::ImageContent *>(content.get());
    support_->setFrame(frame);
    support_->setImage(strokeSupport(picture ? picture->source() : nullptr, scale, onjeom::support(isLight(*this))));
}

void Caption::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    carried_.reset();
    setNeedsLayout();
}

// ---- Glyph ----

Glyph::Glyph(std::string_view name, double size, Role role, bool supported, uiui::ImageSymbolWeight weight)
    : name_(name), size_(size), role_(role), weight_(weight), support_(supported ? supportView() : nullptr) {
    setUserInteractionEnabled(false);
    picture_->setUserInteractionEnabled(false);
    picture_->setShouldAdaptToMaterials(false);
    picture_->setContentGravity(ipr::ContentGravity::Center);
    picture_->setImage(symbol(name_, size_, weight_));
    picture_->setTintColor(tone(role_));
}

void Glyph::assemble() {
    if (support_) addSubview(support_);
    addSubview(picture_);
}

void Glyph::setSymbol(std::string_view name) {
    if (name_ == name) return;
    name_ = name;
    picture_->setImage(symbol(name_, size_, weight_));
    supportedScale_ = 0;
    setNeedsLayout();
}

void Glyph::setRole(Role role) {
    if (role_ == role) return;
    role_ = role;
    picture_->setTintColor(tone(role_));
}

void Glyph::layoutSubviews() {
    picture_->setFrame(bounds());
    if (!support_) return;
    support_->setFrame(bounds());
    const double scale = pixelScale(*this);
    const bool light = isLight(*this);
    if (scale == supportedScale_ && light == supportedLight_) return;
    supportedScale_ = scale;
    supportedLight_ = light;
    auto drawn = picture_->image();
    // The pixels the image view shows, not those of the scale the symbol was made for
    if (drawn) drawn = drawn->applyingSymbolConfiguration(uiui::ImageSymbolConfiguration::withDisplayScale(scale));
    support_->setImage(drawn ? strokeSupport(drawn->source(), drawn->scale(), onjeom::support(light)) : nullptr);
}

void Glyph::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    setNeedsLayout();
}

} // namespace os_lock
