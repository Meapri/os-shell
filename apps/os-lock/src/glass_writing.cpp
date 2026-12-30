#include "glass_writing.hpp"

#include "Scene/ImageContent.h"
#include "Scene/SDFEffect.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Source/Glass/GlassGroupView/GlassGroupView.h"
#include "Source/Glass/GlassLayers/GlassLayers.h"
#include "UiUi/Images/Image.h"
#include "UiUi/Text/StringLayout/StringLayout.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace os_lock {
namespace {

using std::numbers::pi;
using namespace uiui::detail::glass;

constexpr double kFine = 6;   // samples a point
constexpr double kTolerance = .4;                   // points the outline of the circles may be off
constexpr double kStep = .4, kLeastStep = .15;       // between them, in radii
constexpr double kSeams = 1;  // blurs the outline as much as it takes to lose the seams between the circles

// How far every sample is from the nearest one outside, exactly (Felzenszwalb and Huttenlocher)
std::vector<double> distances(const std::vector<uint8_t> &inside, int width, int height) {
    constexpr double kFar = 1e12;
    const size_t w = size_t(width);
    std::vector<double> d(inside.size());
    // Up and down first: a count from above, and one from below
    for (size_t index = 0; index < d.size(); ++index) d[index] = !inside[index] ? 0 : index < w ? 1 : d[index - w] + 1;
    for (size_t index = d.size() - w; index-- > 0;) d[index] = std::min(d[index], d[index + w] + 1);
    for (auto &value : d) value *= value;
    std::vector<double> f(w), z(w + 1);
    std::vector<int> v(w);
    const auto line = [&](size_t start, int count) {
        for (int q = 0; q < count; ++q) f[size_t(q)] = d[start + size_t(q)];
        const auto meet = [&](int q, int p) {
            return ((f[size_t(q)] + double(q) * q) - (f[size_t(p)] + double(p) * p)) / (2. * (q - p));
        };
        size_t k = 0;
        v[0] = 0;
        z[0] = -kFar;
        z[1] = kFar;
        for (int q = 1; q < count; ++q) {
            double s = meet(q, v[k]);
            while (k > 0 && s <= z[k]) s = meet(q, v[--k]);
            v[++k] = q;
            z[k] = s;
            z[k + 1] = kFar;
        }
        k = 0;
        for (int q = 0; q < count; ++q) {
            while (z[k + 1] < q) ++k;
            d[start + size_t(q)] = double(q - v[k]) * (q - v[k]) + f[size_t(v[k])];
        }
    };
    for (int y = 0; y < height; ++y) line(size_t(y) * w, width);
    for (auto &value : d) value = std::sqrt(value);
    return d;
}

std::vector<Disc> trace(const std::string &text, const uiui::Font &font, ipr::Size size) {
    uiui::TextAttributes attributes;
    attributes.font = font;
    const auto layout = uiui::StringLayout::create(uiui::AttributedString(text, attributes), {});
    const auto image = layout ? layout->image({std::ceil(size.width), std::ceil(size.height)}, kFine, {0, 0}) : nullptr;
    if (!image) return {};
    const auto extent = image->source()->pixelSize();
    const int width = int(extent.width), lines = int(extent.height);
    std::vector<uint8_t> pixels;
    if (width <= 0 || lines <= 0 || !image->source()->rasterize(size_t(width), size_t(lines), extent, pixels)) return {};
    // Only the lines with ink, and an empty one on either side
    std::vector<uint8_t> inside(size_t(width) * size_t(lines));
    int first = lines, last = -1;
    for (int y = 0; y < lines; ++y) {
        for (int x = 0; x < width; ++x) {
            if (pixels[(size_t(y) * size_t(width) + size_t(x)) * 4 + 3] < 128) continue;
            inside[size_t(y) * size_t(width) + size_t(x)] = 1;
            first = std::min(first, y);
            last = y;
        }
    }
    if (last < 0) return {};
    first = std::max(0, first - 1);
    last = std::min(lines - 1, last + 1);
    const int height = last - first + 1;
    inside.erase(inside.begin() + std::ptrdiff_t(last + 1) * width, inside.end());
    inside.erase(inside.begin(), inside.begin() + std::ptrdiff_t(first) * width);
    const auto d = distances(inside, width, height);

    // On the axis of a stroke the distance stops growing by one a sample
    std::vector<Disc> ridge, result;
    for (int y = 1; y < height - 1; ++y) {
        for (int x = 1; x < width - 1; ++x) {
            const double *at = &d[size_t(y) * size_t(width) + size_t(x)];
            if (*at < 2.5 * kFine) continue;
            const double dx = at[1] - at[-1], dy = at[width] - at[-width];
            if (dx * dx + dy * dy < 4 * .86 * .86) ridge.push_back({x + .5, y + .5, *at - .5});
        }
    }
    std::stable_sort(ridge.begin(), ridge.end(), [](const Disc &a, const Disc &b) { return a.r > b.r; });

    // Few are enough: one after the other along the stroke, each a step from those before it. Then where a stroke ends, wherever
    // their outline would stay behind the glyph's.
    std::vector<uint8_t> covered(d.size());
    std::vector<double> apart(ridge.size(), std::numeric_limits<double>::max()); // from the nearest one there is, squared
    const auto add = [&](size_t chosen) {
        const Disc disc = ridge[chosen];
        result.push_back(disc);
        for (size_t index = 0; index < ridge.size(); ++index) {
            const double dx = ridge[index].x - disc.x, dy = ridge[index].y - disc.y;
            apart[index] = std::min(apart[index], dx * dx + dy * dy);
        }
        const double r = disc.r + kTolerance * kFine;
        const int top = std::max(0, int(disc.y - r)), bottom = std::min(height - 1, int(disc.y + r));
        for (int y = top; y <= bottom; ++y) {
            const double half = std::sqrt(std::max(0., r * r - (y + .5 - disc.y) * (y + .5 - disc.y)));
            const int left = std::max(0, int(std::ceil(disc.x - half - .5))), right = std::min(width - 1, int(disc.x + half - .5));
            for (int x = left; x <= right; ++x) covered[size_t(y) * size_t(width) + size_t(x)] = 1;
        }
    };
    const auto isApart = [&](size_t index, double step) {
        const double least = step * ridge[index].r;
        return apart[index] >= least * least;
    };
    while (true) {
        size_t next = ridge.size();
        for (size_t index = 0; index < ridge.size(); ++index) {
            if (isApart(index, kStep) && (next == ridge.size() || apart[index] < apart[next])) next = index;
        }
        if (next == ridge.size()) break;
        add(next);
    }
    for (size_t index = 0; index < ridge.size(); ++index) {
        const auto &disc = ridge[index];
        if (!isApart(index, kLeastStep)) continue;
        constexpr int kAround = 48;
        for (int part = 0; part < kAround; ++part) {
            const double angle = 2 * pi * part / kAround;
            const int x = int(disc.x + disc.r * std::cos(angle)), y = int(disc.y + disc.r * std::sin(angle));
            if (x < 0 || y < 0 || x >= width || y >= height || covered[size_t(y) * size_t(width) + size_t(x)]) continue;
            add(index);
            break;
        }
    }
    for (auto &disc : result) disc = {disc.x / kFine, (disc.y + first) / kFine, disc.r / kFine};
    return result;
}

} // namespace

std::shared_ptr<const std::vector<Disc>> traceWriting(const std::string &text, const uiui::Font &font, ipr::Size size) {
    static std::string lastText;
    static ipr::Size lastSize;
    static std::shared_ptr<const std::vector<Disc>> last;
    if (!last || text != lastText || size != lastSize) {
        last = std::make_shared<const std::vector<Disc>>(trace(text, font, size));
        lastText = text;
        lastSize = size;
    }
    return last;
}

// The SDK lights the rim of its glass by brightening what is there, L' = .912 L + .147 with 1.1765 times the color, at half
// strength. A stroke this thin takes five times as much on top of that. Five of them, one over the other, are one like this:
const double kLess = std::pow(1 - .5 * (1 - .912), 5), kMore = .5 * .147 * (1 - kLess) / (.5 * (1 - .912));
const double kColor = std::pow(1 + .5 * .1765, 5);

ipr::ColorMatrix brighter() {
    const auto own = [](double luminance, bool same) { return float((kLess - kColor) * luminance + (same ? kColor : 0)); };
    constexpr double kRed = .2126, kGreen = .7152, kBlue = .0722;
    const float more = float(kMore);
    return {
        own(kRed, true),  own(kGreen, false), own(kBlue, false), 0, more, //
        own(kRed, false), own(kGreen, true),  own(kBlue, false), 0, more, //
        own(kRed, false), own(kGreen, false), own(kBlue, true),  0, more, //
        0, 0, 0, 1, 0,
    };
}

// The line of light: the same outline, lit from everywhere, in one pass
class GlassWriting::Rim final : public uiui::View {
public:
    Rim() {
        setUserInteractionEnabled(false);
        auto light = makeHighlight();
        light.keyHeight = light.fillHeight = 1;
        light.keyAngle = 0;
        light.fillAngle = pi;
        light.keySpread = light.fillSpread = pi;
        // A glow inside the edge rather than a line along it
        light.keyAmount = light.fillAmount = .3;
        light.diffuseAmountScale = .5;
        field_->setEffect(light);
        field_->setGaussianRadius(kSeams);
        field_->addSublayer(shapes_);
        auto vibrant = std::make_shared<ipr::VibrantColorMatrixFilter>();
        vibrant->setClampLimit(1);
        vibrant->setColorMatrix(brighter());
        light_->addSublayer(field_);
        light_->setFilters({vibrant});
        layer()->addSublayer(light_);
    }
    void setDiscs(const std::vector<Disc> &discs) {
        while (elements_.size() > discs.size()) {
            elements_.back()->removeFromSuperlayer();
            elements_.pop_back();
        }
        while (elements_.size() < discs.size()) {
            elements_.push_back(std::make_shared<ipr::SDFElementLayer>());
            shapes_->addSublayer(elements_.back());
        }
        for (size_t index = 0; index < discs.size(); ++index) {
            const auto &[x, y, r] = discs[index];
            elements_[index]->setFrame({x - r, y - r, 2 * r, 2 * r});
            elements_[index]->setCornerRadius(r);
            elements_[index]->setCornerCurve(ipr::CornerCurve::Circular);
        }
    }

protected:
    void layoutSubviews() override {
        light_->setFrame(bounds());
        field_->setFrame(bounds());
        shapes_->setFrame(bounds());
    }

private:
    std::shared_ptr<ipr::Layer> light_ = std::make_shared<ipr::Layer>();
    std::shared_ptr<ipr::SDFLayer> field_ = std::make_shared<ipr::SDFLayer>();
    std::shared_ptr<ipr::Layer> shapes_ = std::make_shared<ipr::Layer>();
    std::vector<std::shared_ptr<ipr::SDFElementLayer>> elements_;
};

GlassWriting::GlassWriting() : body_(std::make_shared<GlassGroupView>()), rim_(std::make_shared<Rim>()) {
    setUserInteractionEnabled(false);
    body_->setGaussianRadius(kSeams);
}

GlassWriting::~GlassWriting() = default;

void GlassWriting::assemble() {
    addSubview(body_);
    addSubview(rim_);
}

void GlassWriting::setDiscs(std::shared_ptr<const std::vector<Disc>> discs) {
    if (discs == discs_) return;
    discs_ = std::move(discs);
    stroke_ = 0;
    std::vector<GlassShape> shapes;
    for (const auto &[x, y, r] : *discs_) {
        shapes.push_back({{x - r, y - r, 2 * r, 2 * r}, r, ipr::CornerCurve::Circular, {}});
        stroke_ = std::max(stroke_, 2 * r);
    }
    updateMaterial();
    body_->setShapes(std::move(shapes));
    rim_->setDiscs(*discs_);
}

// The SDK's recipe of Clear for a piece as thick as a stroke, not as large as all of the writing
void GlassWriting::updateMaterial() {
    if (stroke_ <= 0) return;
    GlassConfiguration look;
    look.variant = GlassVariant::Clear;
    look.userInterfaceStyle = uiui::UserInterfaceStyle::Light;
    look.size = {bounds().size.width, stroke_};
    look.displayScale = std::max(1., traitCollection().displayScale);
    auto glass = GlassMaterialProvider::resolve(look);
    glass.innerRefractionAmount = -2 * stroke_;
    glass.innerRefractionHeight = .2 * stroke_;
    glass.faceWhite = 1.35;
    glass.faceBlack = .38;
    glass.faceSaturation = 1.05;
    glass.blurRadius = .5;
    glass.lightingAmount = 3;
    glass.lightingSpread = glass.highlightSpread = pi;
    glass.shadowColor = {0, 0, 0, 1};
    glass.shadowOpacity = .3;
    glass.shadowRadius = 1.5;
    glass.shadowOffset = 0;
    body_->setResolvedGlass(glass);
}

void GlassWriting::layoutSubviews() {
    body_->setFrame(bounds());
    rim_->setFrame(bounds());
    updateMaterial();
}

void GlassWriting::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    updateMaterial();
}

} // namespace os_lock
