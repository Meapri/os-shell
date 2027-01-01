#include "clock_view.hpp"

#include "clock_shape.hpp"
#include "view_helpers.hpp"

#include "Scene/BackdropLayer.h"
#include "Scene/GradientLayer.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Source/Glass/GlassLayers/GlassLayers.h"
#include "Source/Glass/GlassMaterialProvider/GlassMaterialProvider.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace os_lock {
namespace {
constexpr double kDateHeight = 28;
// The time is cut from a flat sheet of clear glass, like that of iOS 26, and not from the frosted glass of the panels.
// The bend is the "lens" of LiquidGlassKit (github.com/DnV1eX/LiquidGlassKit, LiquidGlassFragment.metal), which has the maths
// of liquid-glass-studio: Snell's law for glass 6 pt thick with an index of 1.1, 70.7 * tan(in - out) pt at the edge and nothing
// from 6 pt on. Ours falls off like a circle, and with these numbers it is never more than 0.5 pt away from that past the first
// half point.
constexpr double kBend = 15, kBendDepth = 5.5;
// The colours are those of the lock screen clock of AndroidLiquidGlass (github.com/Kyant0/AndroidLiquidGlass,
// LockScreenContent.kt): a quarter of white over the picture, its colours 1.5 times as strong, blurred by 2 dp at their size. What
// makes the picture darker there is left out: it is for a picture that is under a black veil already.
constexpr double kWhite = 1, kBlack = 0.25, kSaturation = 0.75 * 1.5, kBlur = 0.45;
// The digits are put together from circles, and a picture bent this hard shows every one of them
constexpr double kSmooth = 1;
// The shade it throws on the picture is that of the lens, closer to the glass as this lies flat on it
constexpr double kShadowOpacity = 0.2, kShadowRadius = 3.5, kShadowOffset = 1;
// How far around the digits their shape is worked out, in points: past the end of the shadow. A few single pixels show where
// that ends, the fainter the farther out. In a movement nobody sees them, but the shape is worked out again for every frame, and
// the sooner, the less its pieces reach into each other.
constexpr double kReach = 20, kReachMoving = 8;

// A very faint line of light runs all the way round. The glass draws it itself, in points and in how far it goes to white, a
// little inside of the edge so that this stays smooth.
constexpr double kLineHeight = 0.9, kLineInset = 0.3, kLineWhite = 0.06;
// The light falls on the edge from the pointer, like on all our glass, and half of it comes out on the other side. It takes a
// drawing of the shape of its own as soon as that is not in its place, and comes
// after the movement.
constexpr double kRimFade = 0.2;
ipr::SDFKeyFillHighlightEffect rimLight(double angle) {
    ipr::SDFKeyFillHighlightEffect light;
    light.keyColor = {1, 1, 1, 1}, light.fillColor = {1, 1, 1, 0.5f};
    light.keyHeight = light.fillHeight = kLineHeight;
    light.keyAngle = angle, light.fillAngle = angle + std::numbers::pi;
    light.keySpread = light.fillSpread = 0.5 * std::numbers::pi;
    light.keyAmount = 0.75, light.fillAmount = 0.6;
    return light;
}

// The rules of liquid-glass-engine (compositor/core.cpp, shaders.hpp), all in points from the middle of the digits, y down.
// Without a pointer the light is far off the top left corner.
constexpr ipr::Point kRestingLight{-1e4, -1e4};
constexpr double kLightHeight = 48, kLightStep = 0.5, kLightReach = 96;
constexpr double kLightTurn = 0.02; // and the angle a light turns by before it is drawn again
constexpr double kFarLight = 0.6; // what is left of the line away from the pointer: here it is what makes the digits solid

// pointerLight: near the box the light is where the pointer is, and far off it hardly moves any more
ipr::Point lightFrom(ipr::Point at, ipr::Size box) {
    constexpr double reach = 120, exact = reach / 2, ease = 200;
    const double dx = at.x - std::clamp(at.x, -box.width / 2, box.width / 2), dy = at.y - std::clamp(at.y, -box.height / 2, box.height / 2);
    const double distance = std::hypot(dx, dy);
    const double kept = distance > exact ? (exact + (reach - exact) * (1 - std::exp((exact - distance) / ease))) / distance : 1;
    return {at.x - dx * (1 - kept), at.y - dy * (1 - kept)};
}

// towards: the side a phone would have to be tilted to. 0 is up, clockwise.
double lightAngle(ipr::Point light, ipr::Size box) {
    const double reach = std::max(box.width / 2, 80.0), x = light.x / reach - 0.22, y = light.y / reach - 0.22;
    return std::hypot(x, y) > 1e-3 ? std::atan2(x, -y) : -0.25 * std::numbers::pi;
}

// pointLight: how much of it reaches what is `d` away from it, when the nearest part of the digits is `nearest` away
double litAt(double d, double nearest) {
    const double rise = nearest + kLightHeight, near = rise * rise / (rise * rise + std::max(d * d - nearest * nearest, 0.0));
    const double far = std::clamp((nearest - 8) / (kLightReach - 8), 0.0, 1.0);
    return near * near * (1 - far * far * (3 - 2 * far));
}
} // namespace

namespace glass = uiui::detail::glass;

// What uiui's GlassGroupView does, for the shape of the digits. That view works out its shape 100 pt around every
// piece of it: with a few hundred of them the screen would be locked 0.1 s later.
struct ClockView::Digits {
    std::shared_ptr<ipr::SDFLayer> outline = std::make_shared<ipr::SDFLayer>(), rim = std::make_shared<ipr::SDFLayer>();
    std::shared_ptr<ipr::PortalLayer> outlineAgain = std::make_shared<ipr::PortalLayer>();
    std::shared_ptr<ipr::GradientLayer> nearLight = std::make_shared<ipr::GradientLayer>();
    std::shared_ptr<ipr::Layer> pieces;
    ipr::Size size;
    ipr::Point light = kRestingLight;
    glass::GlassLayers layers{outline, rim};

    Digits(ipr::Layer &parent, ipr::Layer &above) {
        outline->setCompositesInParent(false);
        outline->setGaussianRadius(kSmooth);
        rim->setGaussianRadius(kSmooth);
        reach(kReach);
        parent.addSublayer(outline);
        rim->addSublayer(outlineAgain);
        layers.highlightStage()->setFilters({}); // white light, not the picture made brighter
        parent.addSublayer(layers.backdropStage());
        above.addSublayer(layers.highlightStage());
        nearLight->setType(ipr::GradientType::Radial);
        nearLight->setNoiseScale(0);
        above.setMask(nearLight);
    }

    void reach(double points) { outline->setEffect(ipr::SDFOutputEffect{.maximum = points}); }

    // Only what can be seen is drawn again
    void shine(ipr::Point from) {
        const double turn = std::abs(std::remainder(lightAngle(from, size) - lightAngle(light, size), 2 * std::numbers::pi));
        const bool near = std::min(distance(from), distance(light)) < kLightReach;
        if (turn < kLightTurn && !(near && std::hypot(from.x - light.x, from.y - light.y) > kLightStep)) return;
        light = from;
        shine();
    }

    double distance(ipr::Point from) const {
        return std::hypot(std::max(std::abs(from.x) - size.width / 2, 0.0), std::max(std::abs(from.y) - size.height / 2, 0.0));
    }

    void shine() {
        rim->setEffect(rimLight(lightAngle(light, size)));
        const double nearest = distance(light);
        constexpr int parts = 12;
        constexpr double reach = 240;
        std::vector<ipr::Color> lit;
        for (int i = 0; i <= parts; ++i) {
            lit.push_back({1, 1, 1, float(kFarLight + (1 - kFarLight) * litAt(reach * i / parts, nearest))});
        }
        nearLight->setColors(std::move(lit));
        const auto area = nearLight->bounds().size;
        const ipr::Point middle{0.5 + light.x / area.width, 0.5 + light.y / area.height};
        nearLight->setStartPoint(middle);
        nearLight->setEndPoint({middle.x + reach / area.width, middle.y + reach / area.height});
    }

    void draw(const ClockShape &shape, double scale) {
        size = {shape.width, shape.height};
        glass::ResolvedGlass material;
        material.innerRefractionAmount = -kBend;
        material.innerRefractionHeight = kBendDepth;
        material.backdropScale = {glass::GlassBackdropScale::Kind::Fixed, 1}; // sharp
        material.blurRadius = kBlur;
        material.blurOpacity0 = material.blurOpacity1 = material.blurOpacity2 = material.blurOpacity3 = 1;
        material.faceWhite = kWhite;
        material.faceBlack = kBlack;
        material.faceSaturation = kSaturation;
        material.faceOpacity = 1;
        material.shadowColor = {0, 0, 0, 1};
        material.shadowOpacity = kShadowOpacity;
        material.shadowRadius = kShadowRadius;
        material.shadowOffset = kShadowOffset;
        material.lightingAmount = 0.01; // from every side; with none at all there is no line
        material.lightingSpread = std::numbers::pi;
        material.lightingHeight = kLineHeight;
        material.lightingOffset = kLineInset;
        material.lightingColorBias = kLineWhite;
        layers.apply(material);
        layers.setDisplayScale(scale);

        const ipr::Rect extent{-kReach, -kReach, shape.width + 2 * kReach, shape.height + 2 * kReach}, inside{0, 0, extent.size.width, extent.size.height};
        const auto place = [](ipr::Layer &layer, ipr::Rect area) {
            layer.setBounds(area);
            layer.setPosition({area.origin.x + area.size.width / 2, area.origin.y + area.size.height / 2});
        };
        outline->setFrame(extent);
        rim->setFrame(extent);
        outlineAgain->setFrame(inside);
        place(*layers.highlightStage(), extent);
        nearLight->setFrame(extent);
        shine();
        place(*layers.backdropStage(), {0, 0, shape.width, shape.height});
        static_cast<ipr::BackdropLayer &>(*layers.backdropStage()).setMarginWidth(glass::sdfBackdropMargin(material));

        const auto before = std::exchange(pieces, std::make_shared<ipr::Layer>());
        pieces->setFrame(inside);
        for (const auto &piece : inRounds(shape.pieces, 2 * kReachMoving)) {
            const auto element = std::make_shared<ipr::SDFElementLayer>();
            element->setFrame({piece.x + kReach, piece.y + kReach, piece.width, piece.height});
            element->setCornerRadius(piece.radius());
            element->setCornerCurve(ipr::CornerCurve::Circular);
            pieces->addSublayer(element);
        }
        if (before) before->removeFromSuperlayer();
        outline->addSublayer(pieces);
        outlineAgain->setSourceLayer(pieces);
    }
};

ClockView::ClockView() : glass_(std::make_shared<uiui::View>()), rim_(std::make_shared<uiui::View>()) {
    setUserInteractionEnabled(false);
    date_ = makeLabel(20, uiui::FontWeight::Semibold, ShellPalette::secondary, uiui::TextAlignment::Center);
}

ClockView::~ClockView() = default;

void ClockView::assemble() {
    addSubview(date_);
    addSubview(glass_);
    addSubview(rim_);
    digits_ = std::make_unique<Digits>(*glass_->layer(), *rim_->layer());
}

void ClockView::setTime(const std::string &date, const std::string &time) {
    if (date != date_->text()) date_->setText(date);
    if (time == time_) return;
    time_ = time;
    setNeedsLayout();
}

void ClockView::setPointer(ipr::Point at) {
    pointer_ = at;
    if (!moving_) follow();
}

void ClockView::follow() {
    if (!pointer_ || !drawnScale_) return;
    const auto middle = glass_->center();
    performWithoutAnimation([&] { digits_->shine(lightFrom({pointer_->x - middle.x, pointer_->y - middle.y}, glass_->bounds().size)); });
}

void ClockView::setMoving(bool moving) {
    moving_ = moving;
    digits_->reach(moving ? kReachMoving : kReach);
    if (moving) {
        performWithoutAnimation([this] { rim_->setAlpha(0); });
    } else {
        follow();
        animate(kRimFade, 0, uiui::AnimationOptions(uiui::AnimationCurve::EaseOut), [this] { rim_->setAlpha(1); });
    }
}

void ClockView::layoutSubviews() {
    View::layoutSubviews();
    const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
    date_->setFrame(snapped({0, 0, bounds().size.width, kDateHeight}, *this));
    addSoftShadow(*date_, 6, 1, 0.30f);
    const auto shape = clockShape(time_);
    const auto area = snapped({(bounds().size.width - shape.width) / 2, kDateHeight + 14, shape.width, shape.height}, *this);
    glass_->setFrame(area);
    rim_->setFrame(area);
    if (time_ == drawnTime_ && scale == drawnScale_) return;
    drawnTime_ = time_;
    drawnScale_ = scale;
    digits_->draw(shape, scale);
    if (!moving_) follow();
}

void ClockView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    setNeedsLayout();
}

} // namespace os_lock
