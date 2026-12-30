#include "face_id_painter.hpp"

#include "Scene/ImageContent.h"
#include "onjeom.hpp"

#include <cairo.h>

#include <algorithm>
#include <array>
#include <cmath>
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

Rgb rgb(Role role, bool light) {
    const auto color = role(light).components();
    return {color.red, color.green, color.blue};
}

void setColor(cairo_t *cr, Rgb color, double alpha) {
    cairo_set_source_rgba(cr, color.r, color.g, color.b, unit(alpha));
}

// ---- The glyph, in units of half its extent ----

// Turned by yaw and pitch, and seen from not too far away
Point project(double x, double y, double z, double yaw, double pitch) {
    const double x1 = x * std::cos(yaw) + z * std::sin(yaw), z1 = z * std::cos(yaw) - x * std::sin(yaw);
    const double y1 = y * std::cos(pitch) + z1 * std::sin(pitch), z2 = z1 * std::cos(pitch) - y * std::sin(pitch);
    const double near = 6.5 / (6.5 - z2);
    return {x1 * near, y1 * near};
}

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

void addBrackets(cairo_t *cr, double size, double closed, double opened, double yaw, double pitch) {
    constexpr double kOpenSpan = 1 - kBracketGap / (1 - kBracketRadius + kBracketRadius * pi / 4);
    constexpr int kSteps = 28;
    const double span = mix(kOpenSpan, 1, closed);
    cairo_new_path(cr);
    for (int corner = 0; corner < 4; ++corner) {
        const double turn = corner * pi / 2, c = std::round(std::cos(turn)), s = std::round(std::sin(turn));
        if (closed < 0.995) cairo_new_sub_path(cr);
        // The last one is at the top right, where the ring opens: its end stays behind
        const double end = corner == 3 ? 1 - opened : 1;
        for (int step = 0; step <= kSteps; ++step) {
            const Point p = bracketPoint(span * (end * 2.0 * step / kSteps - 1), closed);
            const Point q = project((p.x * c - p.y * s) * size, (p.x * s + p.y * c) * size, 0, yaw, pitch);
            cairo_line_to(cr, q.x, q.y);
        }
    }
    if (closed >= 0.995 && opened < 0.005) cairo_close_path(cr);
}

void addFace(cairo_t *cr, const FaceIdPose &pose) {
    // The nose is closest to the viewer, so it moves the most
    constexpr double kEyes = 0.30, kNose = 0.42, kMouth = 0.34;
    const double size = 0.62 + 0.38 * pose.face;
    const auto at = [&](double x, double y, double z) {
        return project(x * size, y * size, z, 0, 0);
    };
    const auto move = [&](Point p) { cairo_move_to(cr, p.x, p.y); };
    const auto line = [&](Point p) { cairo_line_to(cr, p.x, p.y); };
    const auto curve = [&](Point a, Point b, Point p) { cairo_curve_to(cr, a.x, a.y, b.x, b.y, p.x, p.y); };
    cairo_new_path(cr);
    const double open = 0.115;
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
    constexpr std::array<Point, 3> kPoints{{{-0.42, 0.02}, {-0.10, 0.34}, {0.80, -0.60}}};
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

void drawGlyph(cairo_t *cr, const FaceIdPose &pose, bool light) {
    const Rgb plain = mix(rgb(onjeom::ink, light), rgb(onjeom::sub, light), unit(pose.resting));
    const Rgb ink = mix(plain, rgb(onjeom::ok, light), unit(pose.green));
    const Rgb frame = mix(mix(plain, rgb(onjeom::point, light), unit(pose.locked)), rgb(onjeom::ok, light), unit(pose.green));
    // Two points, the weight of the name below it
    const double weight = 2 / pose.glyph;
    cairo_save(cr);
    cairo_scale(cr, pose.glyph, pose.glyph);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_width(cr, weight);

    const double closed = unit(pose.closed), size = pose.brackets;
    setColor(cr, frame, pose.ink);
    if (pose.tumble > 0.001 && pose.tumble < pi - 0.001) {
        // Three rings, each around an axis of its own. They lie in one plane when they start and when they end.
        const double flat = std::abs(std::cos(pose.tumble));
        addBrackets(cr, size, closed, 0, pose.tumble, 0);
        cairo_stroke(cr);
        addBrackets(cr, size, closed, 0, 0, -pose.tumble);
        setColor(cr, frame, pose.ink * mix(0.78, 1, flat * flat));
        cairo_stroke(cr);
        cairo_save(cr);
        cairo_rotate(cr, pi / 4);
        addBrackets(cr, size, 1, 0, pose.tumble, 0);
        cairo_restore(cr);
        cairo_set_line_width(cr, weight * 0.8);
        setColor(cr, frame, pose.ink * 0.5 * closed);
        cairo_stroke(cr);
        cairo_set_line_width(cr, weight);
    } else {
        addBrackets(cr, size, closed, 0.34 * unit(pose.opened), 0, 0);
        cairo_stroke(cr);
    }
    if (pose.face > 0.01) {
        addFace(cr, pose);
        setColor(cr, ink, pose.ink * pose.face);
        cairo_stroke(cr);
    }
    if (pose.check > 0.01) {
        addCheck(cr, unit(pose.check));
                setColor(cr, ink, pose.ink);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

// The opposite tone, one pixel around the strokes and under them: what keeps the thin colored ones apart from a fold
// of the silk. There is no light and no shadow, and nothing where there is no stroke.
void addSupport(std::vector<uint8_t> &pixels, size_t stride, int size, bool light) {
    std::vector<uint8_t> strokes(size_t(size) * size_t(size));
    const auto at = [&](int x, int y) -> uint8_t & { return strokes[size_t(y) * size_t(size) + size_t(x)]; };
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) at(x, y) = pixels[size_t(y) * stride + size_t(x) * 4 + 3];
    }
    const Rgb color = rgb(onjeom::support, light);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            double grown = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (x + dx < 0 || y + dy < 0 || x + dx >= size || y + dy >= size) continue;
                    grown = std::max(grown, at(x + dx, y + dy) * (dx && dy ? .586 : 1));
                }
            }
            uint8_t *p = &pixels[size_t(y) * stride + size_t(x) * 4];
            const double under = grown * (1 - p[3] / 255.0);
            if (under < 0.5) continue;
            for (const auto &[channel, value] : {std::pair{0, color.b}, {1, color.g}, {2, color.r}, {3, 1.0}}) {
                p[channel] = uint8_t(std::min(255L, std::lround(p[channel] + under * value)));
            }
        }
    }
}

class FaceSource final : public ipr::ImageSource {
public:
    FaceSource(const FaceIdPose &pose, double scale, bool light)
        : pose_(pose), scale_(scale), light_(light), size_(int(std::lround(kFaceIdCanvas * scale))) {}
    ipr::Size pixelSize() const override { return {double(size_), double(size_)}; }
    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(size_) || height < size_t(size_)) return false;
        const size_t stride = width * 4;
        pixels.assign(stride * height, 0);
        {
            const Surface surface(cairo_image_surface_create_for_data(pixels.data(), CAIRO_FORMAT_ARGB32, size_, size_, int(stride)));
            const Context context(cairo_create(surface.get()));
            cairo_translate(context.get(), size_ / 2.0, size_ / 2.0);
            cairo_scale(context.get(), scale_, scale_);
            drawGlyph(context.get(), pose_, light_);
            cairo_surface_flush(surface.get());
        }
        // Plain ink stands on the silk by itself
        if (pose_.locked > 0.01 || pose_.green > 0.01 || pose_.resting > 0.01) addSupport(pixels, stride, size_, light_);
        return true;
    }

private:
    FaceIdPose pose_;
    double scale_;
    bool light_;
    int size_;
};

} // namespace

std::shared_ptr<const uiui::Image> faceIdImage(const FaceIdPose &pose, double scale, bool light) {
    return uiui::Image::fromSource(std::make_shared<FaceSource>(pose, scale, light), scale);
}

} // namespace os_lock
