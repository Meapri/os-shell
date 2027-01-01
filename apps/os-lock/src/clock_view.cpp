#include "clock_view.hpp"

#include "clock_shape.hpp"
#include "password_field.hpp"
#include "view_helpers.hpp"

#include "Scene/BackdropLayer.h"
#include "Scene/GradientLayer.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Source/Application/Internal/GlobalState.h"
#include "Source/Glass/GlassLayers/GlassLayers.h"
#include "Source/Glass/GlassMaterialProvider/GlassMaterialProvider.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace os_lock {
namespace {
constexpr double kDateHeight = 28;
// The digits are put together from circles, and a picture bent this hard shows every one of them
constexpr double kSmooth = 1;
// How far around the digits their shape is worked out, in points.
constexpr double kReach = 20, kReachMoving = 8;
constexpr double kRimFade = 0.2;

// The digits are of the glass of the password's capsule, but that is made for a sheet, and a stroke is all rim: what is as wide as
// its blur would be a flat grey. So these are the capsule's numbers by the share that a stroke takes of each.
constexpr double kBlur = 0.25; // what lies behind stays a picture, bent by the lens
constexpr double kLift = 0.8; // of black towards white: less of it leaves the colors their depth
constexpr double kWhite = 1.15;
// A bevel the light falls on from the upper left, and less of it from inside the edge across
constexpr double kBevel = 5, kBevelAcross = 2.5, kBevelLight = 0.7, kBevelLightAcross = 0.5;
constexpr double kBevelAngle = -0.6;
// Wide and faint, as below the panels: a narrow one would be a dark line around every stroke. What kReachMoving cuts off of it
// while they move is 2 % black.
constexpr double kShadow = 0.2, kShadowRadius = 10, kShadowDrop = 3;
constexpr double kGlow = 0.6; // of the face along the rim, in place of the dark pixel around a sheet

ipr::SDFKeyFillHighlightEffect bevel() {
    ipr::SDFKeyFillHighlightEffect light;
    light.keyHeight = kBevel;
    light.keyAngle = kBevelAngle;
    light.keySpread = 1.4;
    light.keyAmount = kBevelLight;
    light.fillHeight = kBevelAcross;
    light.fillAngle = kBevelAngle + std::numbers::pi;
    light.fillSpread = 1.1;
    light.fillAmount = kBevelLightAcross;
    light.curvature = 0.75;
    return light;
}

// The light of the pointer on the edge: a line all along it, which a mask leaves only where the light reaches
ipr::SDFKeyFillHighlightEffect pointerLine() {
    ipr::SDFKeyFillHighlightEffect line;
    line.keyHeight = line.fillHeight = 1.5;
    line.fillAngle = std::numbers::pi;
    line.keySpread = line.fillSpread = std::numbers::pi;
    line.keyAmount = line.fillAmount = 0.5;
    return line;
}

// The rules of liquid-glass-engine (compositor/core.cpp, shaders.hpp), all in points from the middle of the digits, y down.
// Without a pointer the light is far off the top left corner.
constexpr ipr::Point kRestingLight{-1e4, -1e4};
constexpr double kLightHeight = 104, kLightStep = 0.5, kLightReach = 200;

// pointerLight: near the box the light is where the pointer is, and far off it hardly moves any more
ipr::Point lightFrom(ipr::Point at, ipr::Size box) {
    constexpr double reach = 240, exact = reach / 2, ease = 200;
    const double dx = at.x - std::clamp(at.x, -box.width / 2, box.width / 2), dy = at.y - std::clamp(at.y, -box.height / 2, box.height / 2);
    const double distance = std::hypot(dx, dy);
    const double kept = distance > exact ? (exact + (reach - exact) * (1 - std::exp((exact - distance) / ease))) / distance : 1;
    return {at.x - dx * (1 - kept), at.y - dy * (1 - kept)};
}

// pointLight: how much of it reaches what is `d` away from it, when the nearest part of the digits is `nearest` away
double litAt(double d, double nearest) {
    const double rise = nearest + kLightHeight, near = rise * rise / (rise * rise + std::max(d * d - nearest * nearest, 0.0));
    const double far = std::clamp((nearest - 16) / (kLightReach - 16), 0.0, 1.0);
    return near * near * (1 - far * far * (3 - 2 * far));
}
} // namespace

namespace glass = uiui::detail::glass;

// What uiui's GlassGroupView does, for the shape of the digits. That view works out its shape 100 pt around every
// piece of it: with a few hundred of them the screen would be locked 0.1 s later.
struct ClockView::Digits {
    std::shared_ptr<ipr::SDFLayer> outline = std::make_shared<ipr::SDFLayer>(), rim = std::make_shared<ipr::SDFLayer>(),
                                   line = std::make_shared<ipr::SDFLayer>();
    std::shared_ptr<ipr::PortalLayer> rimOutline = std::make_shared<ipr::PortalLayer>(), lineOutline = std::make_shared<ipr::PortalLayer>();
    std::shared_ptr<ipr::GradientLayer> nearLight = std::make_shared<ipr::GradientLayer>();
    std::shared_ptr<ipr::Layer> lineStage = std::make_shared<ipr::Layer>(); // an SDF layer takes no mask
    std::shared_ptr<ipr::Layer> pieces;
    ipr::Size size;
    ipr::Point light = kRestingLight;
    glass::GlassLayers layers{outline, rim};

    Digits(ipr::Layer &parent, ipr::Layer &above) {
        outline->setCompositesInParent(false);
        outline->setGaussianRadius(kSmooth);
        rim->setGaussianRadius(kSmooth);
        line->setGaussianRadius(kSmooth);
        line->setEffect(pointerLine());
        reach(kReach);
        parent.addSublayer(outline);
        rim->addSublayer(rimOutline);
        line->addSublayer(lineOutline);
        parent.addSublayer(layers.backdropStage());
        parent.addSublayer(layers.highlightStage());
        nearLight->setType(ipr::GradientType::Radial);
        nearLight->setNoiseScale(0);
        lineStage->addSublayer(line);
        lineStage->setMask(nearLight);
        above.addSublayer(lineStage);
    }

    void reach(double points) { outline->setEffect(ipr::SDFOutputEffect{.maximum = points}); }

    // Only what can be seen is drawn again
    void shine(ipr::Point from) {
        const bool near = std::min(distance(from), distance(light)) < kLightReach;
        if (!near || std::hypot(from.x - light.x, from.y - light.y) <= kLightStep) return;
        light = from;
        shine();
    }

    double distance(ipr::Point from) const {
        return std::hypot(std::max(std::abs(from.x) - size.width / 2, 0.0), std::max(std::abs(from.y) - size.height / 2, 0.0));
    }

    void shine() {
        const double nearest = distance(light);
        lineStage->setCompositesInParent(nearest < kLightReach);
        constexpr int parts = 12;
        constexpr double reach = 240;
        std::vector<ipr::Color> lit;
        for (int i = 0; i <= parts; ++i) {
            lit.push_back({1, 1, 1, float(litAt(reach * i / parts, nearest))});
        }
        nearLight->setColors(std::move(lit));
        const auto area = nearLight->bounds().size;
        const ipr::Point middle{0.5 + light.x / area.width, 0.5 + light.y / area.height};
        nearLight->setStartPoint(middle);
        nearLight->setEndPoint({middle.x + reach / area.width, middle.y + reach / area.height});
    }

    void draw(const ClockShape &shape, double scale) {
        size = {shape.width, shape.height};
        useShellGlass();
        // Only the light glass: dark digits can be read neither on a bright picture nor on the dark silk
        glass::GlassConfiguration config;
        config.variant = glass::GlassVariant::Regular;
        config.userInterfaceStyle = uiui::UserInterfaceStyle::Light;
        config.size = {PasswordField::kHeight, PasswordField::kHeight};
        config.displayScale = scale;
        // Follow the desktop slider smoothly, but keep a floor below 50% so the digits stay legible even at 0%.
        constexpr double kMinClockTint = 0.25;
        const double rawTint = std::clamp(uiui::detail::GlobalState::shared().glassTintAmount(), 0.0, 1.0);
        config.tintAmount = rawTint < 0.5 ? kMinClockTint + (0.5 - kMinClockTint) * (rawTint / 0.5) : rawTint;
        auto material = glass::GlassMaterialProvider::resolve(config);
        // One lens from either edge to the middle of the stroke, where the two meet without a seam
        const double stroke = std::max(shape.stroke, 16.0);
        material.innerRefractionAmount = -stroke;
        material.innerRefractionHeight = material.blurFillRampDepth = stroke / 2;
        material.blurDistance = -stroke / 2;
        material.blurRadius *= kBlur;
        material.blurFillRadius *= kBlur;
        material.faceBlack *= kLift;
        material.faceFillOpacity *= kWhite;
        material.lightingAmount = kGlow;
        material.lightingHeight = stroke / 3;
        material.lightingOffset = 0;
        material.lightingColorBias = 0.25;
        material.shadowColor = {0, 0, 0, 1};
        material.shadowOpacity = kShadow;
        material.shadowRadius = kShadowRadius;
        material.shadowOffset = kShadowDrop;
        layers.apply(material);
        rim->setEffect(bevel()); // in place of the line around a sheet
        layers.setDisplayScale(scale);

        const ipr::Rect extent{-kReach, -kReach, shape.width + 2 * kReach, shape.height + 2 * kReach}, inside{0, 0, extent.size.width, extent.size.height};
        const auto place = [](ipr::Layer &layer, ipr::Rect area) {
            layer.setBounds(area);
            layer.setPosition({area.origin.x + area.size.width / 2, area.origin.y + area.size.height / 2});
        };
        outline->setFrame(extent);
        rim->setFrame(extent);
        rimOutline->setFrame(inside);
        lineStage->setFrame(extent);
        line->setFrame(inside);
        lineOutline->setFrame(inside);
        place(*layers.highlightStage(), extent);
        nearLight->setFrame(inside);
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
        rimOutline->setSourceLayer(pieces);
        lineOutline->setSourceLayer(pieces);
    }
};

ClockView::ClockView() : glass_(std::make_shared<uiui::View>()), rim_(std::make_shared<uiui::View>()) {
    setUserInteractionEnabled(false);
    date_ = makeWallpaperLabel(20, uiui::FontWeight::Semibold, ShellPalette::primary);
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
