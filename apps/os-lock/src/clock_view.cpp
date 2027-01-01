#include "clock_view.hpp"

#include "clock_shape.hpp"
#include "view_helpers.hpp"

#include "Scene/BlurFilter.h"
#include "Scene/ColorMatrix.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/ImageContent.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

namespace os_lock {
namespace {

// The date sits close on the digits, as one unified Solid pair: 14 pt from its foot to their top.
constexpr double kDateTop = 8, kDateHeight = 28, kDateSize = 21, kDigitsTop = 42;
// iOS 16-26 default Solid (vibrant frosted translucent) swatch: softly blurred wallpaper color
// glows smoothly through both date and digits with zero refraction or specular rim.
constexpr double kBackdropScale = 0.5;
constexpr double kFrostedBlurRadius = 18.0;
constexpr float kLuminanceGain = 0.32f;
constexpr float kChromaGain = 0.68f;
constexpr float kWhiteBias = 0.74f;
// Wide, feather-soft ambient drop shadow behind the vibrant solid pair.
constexpr double kShadowRadius = 10.0, kShadowOffset = 2.0;
constexpr float kShadowOpacity = 0.28f;

// Rec. 709 luminance-and-chroma vibrancy matrix (same formula as UiUi VibrancyEffect):
// out = luminanceGain * luma + chromaGain * (rgb - luma) + bias.
constexpr ipr::ColorMatrix makeSolidVibrancyMatrix(float luminanceGain, float chromaGain, float bias) {
    constexpr float kLumaR = 0.2126f, kLumaG = 0.7152f, kLumaB = 0.0722f;
    const float diff = luminanceGain - chromaGain;
    const float r = diff * kLumaR, g = diff * kLumaG, b = diff * kLumaB;
    return {
        chromaGain + r, g,              b,              0.0f, bias,
        r,              chromaGain + g, b,              0.0f, bias,
        r,              g,              chromaGain + b, 0.0f, bias,
        0.0f,           0.0f,           0.0f,           1.0f, 0.0f,
    };
}

class SolidClockSource final : public ipr::ImageSource {
public:
    SolidClockSource(ClockSolidLayout layout, double scale)
        : layout_(std::move(layout)),
          scale_(scale),
          width_(std::max(1, int(std::ceil(layout_.width * scale)))),
          height_(std::max(1, int(std::ceil(layout_.height * scale)))) {}

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }

    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(width_) || height < size_t(height_)) return false;
        pixels.resize(width * height * 4);
        return renderClockSolid(layout_, scale_, pixels, width_, height_, int(width * 4));
    }

private:
    ClockSolidLayout layout_;
    double scale_;
    int width_, height_;
};

} // namespace

ClockView::ClockView()
    : vibrantHost_(std::make_shared<uiui::View>()),
      backdrop_(std::make_shared<ipr::BackdropLayer>()),
      maskView_(std::make_shared<uiui::View>()),
      date_(std::make_shared<uiui::Label>()),
      digits_(std::make_shared<uiui::ImageView>()) {
    setUserInteractionEnabled(false);
    setShouldAdaptToMaterials(false);
    addSoftShadow(*this, kShadowRadius, kShadowOffset, kShadowOpacity);

    vibrantHost_->setUserInteractionEnabled(false);
    vibrantHost_->setShouldAdaptToMaterials(false);

    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(kFrostedBlurRadius);
    blur->setHardEdges(true);
    auto vibrancy = std::make_shared<ipr::ColorMatrixFilter>();
    vibrancy->setColorMatrix(makeSolidVibrancyMatrix(kLuminanceGain, kChromaGain, kWhiteBias));

    backdrop_->setScale(kBackdropScale);
    backdrop_->setMarginWidth(kFrostedBlurRadius * 3.0);
    backdrop_->setFilters({std::move(blur), std::move(vibrancy)});
    vibrantHost_->layer()->addSublayer(backdrop_);

    maskView_->setUserInteractionEnabled(false);
    date_->setFont(uiui::Font::systemFont(kDateSize, uiui::FontWeight::Semibold));
    date_->setTextColor(uiui::Color(1.f, 1.f, 1.f, 1.f));
    date_->setTextAlignment(uiui::TextAlignment::Center);
    date_->setUserInteractionEnabled(false);

    digits_->setContentGravity(ipr::ContentGravity::ResizeAspect);
    digits_->setUserInteractionEnabled(false);
}

ClockView::~ClockView() = default;

void ClockView::assemble() {
    maskView_->addSubview(date_);
    maskView_->addSubview(digits_);
    addSubview(vibrantHost_);
    vibrantHost_->setMask(maskView_);
}

void ClockView::setTime(const std::string &date, const std::string &time) {
    bool changed = false;
    if (date != date_->text()) {
        date_->setText(date);
        changed = true;
    }
    if (time != time_) {
        time_ = time;
        changed = true;
    }
    if (changed) setNeedsLayout();
}

void ClockView::layoutSubviews() {
    View::layoutSubviews();
    const auto size = bounds().size;
    vibrantHost_->setFrame(bounds());
    backdrop_->setBounds({0, 0, size.width, size.height});
    backdrop_->setPosition({size.width * 0.5, size.height * 0.5});
    maskView_->setFrame({0, 0, size.width, size.height});

    const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
    // View::setMask detaches maskView_ from subviews_, so displayScale changes don't propagate automatically.
    if (maskView_->traitOverrides().displayScale != scale) {
        auto overrides = maskView_->traitOverrides();
        overrides.displayScale = scale;
        maskView_->setTraitOverrides(overrides);
    }
    date_->setFrame(snapped({0, kDateTop, size.width, kDateHeight}, *this));
    if (time_ != layoutTime_ || cachedLayout_.height <= 0) {
        layoutTime_ = time_;
        cachedLayout_ = clockSolidLayout(time_);
    }
    const auto &layout = cachedLayout_;
    const auto area = snapped({(size.width - layout.width) / 2, kDigitsTop, layout.width, layout.height}, *this);
    digits_->setFrame(area);
    if (time_ != drawnTime_ || scale != drawnScale_) {
        drawnTime_ = time_;
        drawnScale_ = scale;
        digits_->setImage(uiui::Image::fromSource(std::make_shared<SolidClockSource>(layout, scale), scale));
    }
    // View::setMask detaches maskView_ from subviews_, so trigger its layout pass explicitly to rasterize date_.
    maskView_->layoutIfNeeded();
}

void ClockView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    setNeedsLayout();
}

} // namespace os_lock
