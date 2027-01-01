#include "face_id_painter.hpp"

#include "Scene/ImageContent.h"

#include <cairo.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <vector>

namespace os_lock {
namespace {

using std::numbers::pi;

template <typename T, void (*release)(T *)> struct Release {
    void operator()(T *object) const { release(object); }
};
using Surface = std::unique_ptr<cairo_surface_t, Release<cairo_surface_t, cairo_surface_destroy>>;
using Context = std::unique_ptr<cairo_t, Release<cairo_t, cairo_destroy>>;

struct Point {
    double x = 0, y = 0;
};
struct Rgb {
    double r = 0, g = 0, b = 0;
};

double mix(double a, double b, double t) { return a + (b - a) * t; }
Point mix(Point a, Point b, double t) { return {mix(a.x, b.x, t), mix(a.y, b.y, t)}; }
Rgb mix(Rgb a, Rgb b, double t) { return {mix(a.r, b.r, t), mix(a.g, b.g, t), mix(a.b, b.b, t)}; }
double unit(double value) { return std::clamp(value, 0.0, 1.0); }

void setColor(cairo_t *cr, Rgb color, double alpha) {
    cairo_set_source_rgba(cr, color.r, color.g, color.b, unit(alpha));
}

// ---- The glyph, in units of half its extent ----

// Turned by yaw and pitch, and seen from not too far away. Precomputes the four trig terms once per ring/face.
struct Projector {
    double cy, sy, cp, sp;
    Projector(double yaw, double pitch)
        : cy(std::cos(yaw)), sy(std::sin(yaw)), cp(std::cos(pitch)), sp(std::sin(pitch)) {}
    Point operator()(double x, double y, double z) const {
        const double x1 = x * cy + z * sy, z1 = z * cy - x * sy;
        const double y1 = y * cp + z1 * sp, z2 = z1 * cp - y * sp;
        const double near = 6.5 / (6.5 - z2);
        return {x1 * near, y1 * near};
    }
};

constexpr double kBracketRadius = 0.50, kBracketGap = 0.40;

// A bracket's outline at t: -1 and 1 are the middles of the two sides, 0 is the corner. The corner at bottom right.
Point bracketPoint(double t, double closed) {
    constexpr double kStraight = 1 - kBracketRadius, kArc = kBracketRadius * pi / 4, kLength = kStraight + kArc;
    const double way = std::abs(t) * kLength;
    Point square; // for t >= 0, from the corner down to the middle of the lower side
    if (way < kArc) {
        const double angle = pi / 4 + way / kBracketRadius;
        square = {kStraight + kBracketRadius * std::cos(angle), kStraight + kBracketRadius * std::sin(angle)};
    } else {
        square = {kStraight - (way - kArc), 1};
    }
    if (t < 0) std::swap(square.x, square.y);
    const double angle = pi / 4 * (1 + t);
    return mix(square, {std::cos(angle), std::sin(angle)}, closed);
}

void addBrackets(cairo_t *cr, double size, double closed, double yaw, double pitch) {
    constexpr double kOpenSpan = 1 - kBracketGap / (1 - kBracketRadius + kBracketRadius * pi / 4);
    constexpr int kSteps = 28;
    constexpr std::array<std::pair<double, double>, 4> kTurns = {{{1.0, 0.0}, {0.0, 1.0}, {-1.0, 0.0}, {0.0, -1.0}}};
    static const auto kOpenCurve = [] {
        std::array<Point, kSteps + 1> pts{};
        for (int step = 0; step <= kSteps; ++step) pts[size_t(step)] = bracketPoint(kOpenSpan * (2.0 * step / kSteps - 1), 0.0);
        return pts;
    }();
    static const auto kClosedCurve = [] {
        std::array<Point, kSteps + 1> pts{};
        for (int step = 0; step <= kSteps; ++step) pts[size_t(step)] = bracketPoint(2.0 * step / kSteps - 1, 1.0);
        return pts;
    }();

    std::array<Point, kSteps + 1> localCurve;
    const Point *curve = nullptr;
    if (closed == 0.0) {
        curve = kOpenCurve.data();
    } else if (closed == 1.0) {
        curve = kClosedCurve.data();
    } else {
        const double span = mix(kOpenSpan, 1, closed);
        for (int step = 0; step <= kSteps; ++step) {
            localCurve[size_t(step)] = bracketPoint(span * (2.0 * step / kSteps - 1), closed);
        }
        curve = localCurve.data();
    }

    const Projector proj(yaw, pitch);
    cairo_new_path(cr);
    for (int corner = 0; corner < 4; ++corner) {
        const auto [c, s] = kTurns[size_t(corner)];
        if (closed < 0.995) cairo_new_sub_path(cr);
        for (int step = 0; step <= kSteps; ++step) {
            const Point p = curve[size_t(step)];
            const Point q = proj((p.x * c - p.y * s) * size, (p.x * s + p.y * c) * size, 0);
            cairo_line_to(cr, q.x, q.y);
        }
    }
    if (closed >= 0.995) cairo_close_path(cr);
}

void addFace(cairo_t *cr, const FaceIdPose &pose) {
    // The nose is closest to the viewer, so it moves the most
    constexpr double kEyes = 0.30, kNose = 0.42, kMouth = 0.34;
    const double size = 0.62 + 0.38 * pose.face;
    const Projector proj(pose.yaw, pose.pitch);
    const auto at = [&](double x, double y, double z) {
        return proj(x * size, y * size, z);
    };
    const auto move = [&](Point p) { cairo_move_to(cr, p.x, p.y); };
    const auto line = [&](Point p) { cairo_line_to(cr, p.x, p.y); };
    const auto curve = [&](Point a, Point b, Point p) { cairo_curve_to(cr, a.x, a.y, b.x, b.y, p.x, p.y); };
    cairo_new_path(cr);
    const double open = 0.115 * (1 - pose.blink);
    for (const double side : {-1.0, 1.0}) {
        move(at(side * 0.40, -0.245 - open, kEyes));
        line(at(side * 0.40, -0.245 + open + 0.001, kEyes));
    }
    move(at(0.055, -0.36, kNose - 0.08));
    line(at(0.055, 0.02, kNose));
    curve(at(0.055, 0.105, kNose), at(0.01, 0.13, kNose), at(-0.085, 0.13, kNose));
    const double ends = mix(0.375, 0.455, pose.frown), bend = mix(0.595, 0.455, pose.frown), wide = mix(0.36, 0.29, pose.frown);
    move(at(-wide, ends, kMouth));
    curve(at(-wide * 0.48, bend, kMouth + 0.06), at(wide * 0.48, bend, kMouth + 0.06), at(wide, ends, kMouth));
}

void addCheck(cairo_t *cr, double amount) {
    constexpr std::array<Point, 3> kPoints{{{-0.455, 0.045}, {-0.125, 0.375}, {0.480, -0.335}}};
    const double first = std::hypot(kPoints[1].x - kPoints[0].x, kPoints[1].y - kPoints[0].y);
    const double second = std::hypot(kPoints[2].x - kPoints[1].x, kPoints[2].y - kPoints[1].y);
    const double way = amount * (first + second);
    cairo_new_path(cr);
    cairo_move_to(cr, kPoints[0].x, kPoints[0].y);
    const Point a = mix(kPoints[0], kPoints[1], std::min(1.0, way / first));
    cairo_line_to(cr, a.x, a.y);
    if (way <= first) return;
    const Point b = mix(kPoints[1], kPoints[2], (way - first) / second);
    cairo_line_to(cr, b.x, b.y);
}

void drawGlyph(cairo_t *cr, const FaceIdPose &pose) {
    const Rgb ink = mix(Rgb{0.985, 0.99, 1.0}, Rgb{0.195, 0.880, 0.450}, unit(pose.green));
    // A smaller glyph needs relatively more weight
    const double weight = mix(0.150, 0.128, unit((pose.glyph - 11) / 8));
    cairo_save(cr);
    cairo_scale(cr, pose.glyph, pose.glyph);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_width(cr, weight);

    const double closed = unit(pose.closed), size = pose.brackets;
    setColor(cr, ink, pose.ink);
    if (pose.tumble > 0.001 && pose.tumble < pi - 0.001) {
        // Three rings, each around an axis of its own. They lie in one plane when they start and when they end.
        const double flat = std::abs(std::cos(pose.tumble));
        addBrackets(cr, size, closed, pose.tumble, 0);
        cairo_stroke(cr);
        addBrackets(cr, size, closed, 0, -pose.tumble);
        setColor(cr, ink, pose.ink * mix(0.78, 1, flat * flat));
        cairo_stroke(cr);
        cairo_save(cr);
        cairo_rotate(cr, pi / 4);
        addBrackets(cr, size, 1, pose.tumble, 0);
        cairo_restore(cr);
        cairo_set_line_width(cr, weight * 0.8);
        setColor(cr, ink, pose.ink * 0.5 * closed);
        cairo_stroke(cr);
        cairo_set_line_width(cr, weight);
    } else {
        // The brackets follow the gaze only a little
        addBrackets(cr, size, closed, pose.yaw * 0.28, pose.pitch * 0.28);
        cairo_stroke(cr);
    }
    if (pose.face > 0.01) {
        addFace(cr, pose);
        setColor(cr, ink, pose.ink * pose.face);
        cairo_stroke(cr);
    }
    if (pose.check > 0.01) {
        addCheck(cr, unit(pose.check));
        cairo_set_line_width(cr, weight * 1.12);
        setColor(cr, ink, pose.ink);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

class FaceSource final : public ipr::ImageSource {
public:
    FaceSource(const FaceIdPose &pose, double scale)
        : pose_(pose), scale_(scale), size_(int(std::lround(kFaceIdCanvas * scale))) {}
    ipr::Size pixelSize() const override { return {double(size_), double(size_)}; }
    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(size_) || height < size_t(size_)) return false;
        const size_t bytes = width * height * 4;
        pixels.resize(bytes);
        std::memset(pixels.data(), 0, bytes);
        const Surface surface(cairo_image_surface_create_for_data(pixels.data(), CAIRO_FORMAT_ARGB32, size_, size_, int(width * 4)));
        const Context context(cairo_create(surface.get()));
        cairo_translate(context.get(), size_ / 2.0, size_ / 2.0);
        cairo_scale(context.get(), scale_, scale_);
        drawGlyph(context.get(), pose_);
        cairo_surface_flush(surface.get());
        return true;
    }

private:
    FaceIdPose pose_;
    double scale_;
    int size_;
};

} // namespace

std::shared_ptr<const uiui::Image> faceIdImage(const FaceIdPose &pose, double scale) {
    return uiui::Image::fromSource(std::make_shared<FaceSource>(pose, scale), scale);
}

} // namespace os_lock
