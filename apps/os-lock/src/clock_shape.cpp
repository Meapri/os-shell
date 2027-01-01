#include "clock_shape.hpp"

#include <cairo-ft.h>
#include <fontconfig/fontconfig.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>

namespace os_lock {
namespace {

constexpr double kPointSize = 112;
constexpr double kCorner = 2.5; // how much of either edge a corner loses
constexpr double kFine = ClockMask::kFine;
constexpr double kMargin = 2;

template <typename T, void (*release)(T *)> struct Release {
    void operator()(T *object) const { release(object); }
};
using Surface = std::unique_ptr<cairo_surface_t, Release<cairo_surface_t, cairo_surface_destroy>>;
using Context = std::unique_ptr<cairo_t, Release<cairo_t, cairo_destroy>>;

// Resolve Pretendard Bold via Fontconfig once per process instead of on every render/minute tick.
cairo_font_face_t *clockFontFace() {
    static struct CachedFace {
        cairo_font_face_t *face = nullptr;
        CachedFace() {
            FcPattern *wanted = FcPatternCreate();
            FcPatternAddString(wanted, FC_FAMILY, reinterpret_cast<const FcChar8 *>("Pretendard"));
            FcPatternAddInteger(wanted, FC_WEIGHT, FC_WEIGHT_BOLD);
            FcConfigSubstitute(nullptr, wanted, FcMatchPattern);
            cairo_ft_font_options_substitute(nullptr, wanted);
            FcDefaultSubstitute(wanted);
            FcResult result;
            if (FcPattern *found = FcFontMatch(nullptr, wanted, &result)) {
                face = cairo_ft_font_face_create_for_pattern(found);
                FcPatternDestroy(found);
            }
            FcPatternDestroy(wanted);
        }
        ~CachedFace() {
            if (face) cairo_font_face_destroy(face);
        }
    } cached;
    return cached.face;
}

void selectFont(cairo_t *cr, double pixelSize) {
    if (cairo_font_face_t *face = clockFontFace()) {
        cairo_set_font_face(cr, face);
    }
    cairo_set_font_size(cr, pixelSize);
}

cairo_text_extents_t extentsOf(cairo_t *cr, const char *text) {
    cairo_text_extents_t extents;
    cairo_text_extents(cr, text, &extents);
    return extents;
}

using Path = std::unique_ptr<cairo_path_t, Release<cairo_path_t, cairo_path_destroy>>;
struct Point {
    double x = 0, y = 0;
};
Point operator-(Point a, Point b) { return {a.x - b.x, a.y - b.y}; }
Point between(Point a, Point b, double t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; }
double length(Point a) { return std::hypot(a.x, a.y); }

// A line is a curve as well: its handles are on it
struct Curve {
    Point a, b, c, d;
};
// What is left of it after its first `t`
Curve after(const Curve &s, double t) {
    const auto ab = between(s.a, s.b, t), bc = between(s.b, s.c, t), cd = between(s.c, s.d, t);
    const auto abc = between(ab, bc, t), bcd = between(bc, cd, t);
    return {between(abc, bcd, t), bcd, cd, s.d};
}
Curve reversed(const Curve &s) { return {s.d, s.c, s.b, s.a}; }

// Takes the sharp corners off the current path, as the digits of a phone's lock screen have none
void roundCorners(cairo_t *cr, double cut) {
    const Path path(cairo_copy_path(cr));
    cairo_new_path(cr);
    std::vector<Curve> outline;
    Point start, at;
    const auto lineTo = [&](Point to) {
        if (length(to - at) > 1e-3) outline.push_back({at, between(at, to, 1 / 3.), between(at, to, 2 / 3.), to});
        at = to;
    };
    const auto finish = [&] {
        lineTo(start);
        const size_t count = outline.size();
        std::vector<bool> sharp(count);
        for (size_t i = 0; i < count; ++i) {
            const auto &from = outline[(i + count - 1) % count];
            const auto in = from.d - from.c, out = outline[i].b - outline[i].a;
            sharp[i] = in.x * out.x + in.y * out.y < 0.9 * length(in) * length(out); // turns by more than 26 degrees
        }
        for (size_t i = 0; i < count; ++i) {
            auto &piece = outline[i];
            const Point corner = piece.a;
            const double share = std::min(0.45, cut / std::max(1e-3, length(piece.d - piece.a)));
            const bool next = sharp[(i + 1) % count];
            if (sharp[i]) piece = after(piece, share);
            if (next) piece = reversed(after(reversed(piece), sharp[i] ? share / (1 - share) : share));
            if (i == 0) {
                cairo_move_to(cr, piece.a.x, piece.a.y);
            } else if (sharp[i]) {
                Point end;
                cairo_get_current_point(cr, &end.x, &end.y);
                const auto near = between(end, corner, 0.6), far = between(piece.a, corner, 0.6);
                cairo_curve_to(cr, near.x, near.y, far.x, far.y, piece.a.x, piece.a.y);
            }
            cairo_curve_to(cr, piece.b.x, piece.b.y, piece.c.x, piece.c.y, piece.d.x, piece.d.y);
        }
        if (count > 0 && sharp[0]) {
            const auto near = between(outline.back().d, start, 0.6), far = between(outline[0].a, start, 0.6);
            cairo_curve_to(cr, near.x, near.y, far.x, far.y, outline[0].a.x, outline[0].a.y);
        }
        cairo_close_path(cr);
        outline.clear();
    };
    for (int i = 0; i < path->num_data; i += path->data[i].header.length) {
        const auto *data = &path->data[i];
        const auto point = [data](int index) { return Point{data[index].point.x, data[index].point.y}; };
        switch (data->header.type) {
        case CAIRO_PATH_MOVE_TO: start = at = point(1); break;
        case CAIRO_PATH_LINE_TO: lineTo(point(1)); break;
        case CAIRO_PATH_CURVE_TO:
            outline.push_back({at, point(1), point(2), point(3)});
            at = point(3);
            break;
        case CAIRO_PATH_CLOSE_PATH:
            if (!outline.empty()) finish();
            at = start;
            break;
        }
    }
}

// In samples
struct ClockMetrics {
    double cell = 0, colonCell = 0;
    cairo_text_extents_t zero{}, colon{};
};
const ClockMetrics &metrics() {
    static const ClockMetrics shared = [] {
        const Surface probe(cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1));
        const Context measure(cairo_create(probe.get()));
        selectFont(measure.get(), kPointSize * kFine);
        ClockMetrics all;
        for (char digit = '0'; digit <= '9'; ++digit) {
            const char text[] = {digit, 0};
            all.cell = std::max(all.cell, extentsOf(measure.get(), text).x_advance);
        }
        all.cell *= 0.95; // display sizes want tighter spacing
        all.zero = extentsOf(measure.get(), "0");
        all.colon = extentsOf(measure.get(), ":");
        all.colonCell = all.colon.x_advance * 0.9;
        return all;
    }();
    return shared;
}

// How far every sample is from the next one outside, exactly (Felzenszwalb and Huttenlocher)
std::vector<float> depths(const ClockMask &mask) {
    constexpr float kFar = 1e10f;
    const int w = mask.width, h = mask.height;
    std::vector<float> depth(mask.inside.size());
    for (size_t i = 0; i < depth.size(); ++i) depth[i] = mask.inside[i] ? kFar : 0;
    const size_t longest = size_t(std::max(w, h));
    std::vector<float> f(longest), z(longest + 1);
    std::vector<int> v(longest);
    const auto line = [&](size_t start, size_t step, int n) {
        for (int q = 0; q < n; ++q) f[size_t(q)] = depth[start + size_t(q) * step];
        size_t k = 0;
        v[0] = 0, z[0] = -kFar, z[1] = kFar;
        for (int q = 1; q < n; ++q) {
            const auto meets = [&](int p) { return ((f[size_t(q)] - f[size_t(p)]) + float(q * q - p * p)) / float(2 * (q - p)); };
            float at = meets(v[k]);
            while (k > 0 && at <= z[k]) at = meets(v[--k]);
            v[++k] = q, z[k] = at, z[k + 1] = kFar;
        }
        k = 0;
        for (int q = 0; q < n; ++q) {
            while (z[k + 1] < float(q)) ++k;
            depth[start + size_t(q) * step] = float((q - v[k]) * (q - v[k])) + f[size_t(v[k])];
        }
    };
    for (int x = 0; x < w; ++x) line(size_t(x), size_t(w), h);
    for (int y = 0; y < h; ++y) line(size_t(y) * size_t(w), 1, w);
    for (auto &value : depth) value = std::sqrt(value);
    return depth;
}

// The pieces of one digit in its cell, the thickest first
std::vector<ClockPiece> trace(char character) {
    constexpr double kThinnest = 1.2 * kFine, kSlack = .5;
    constexpr double kDent = .05 * kFine; // how deep the edge may be between two circles
    const auto mask = clockMask(character);
    const auto depth = depths(mask);
    const auto at = [&](int x, int y) { return double(depth[size_t(y) * size_t(mask.width) + size_t(x)]); };
    struct Middle {
        int x, y;
        double depth;
    };
    std::vector<Middle> middles;
    for (int y = 1; y < mask.height - 1; ++y) {
        for (int x = 1; x < mask.width - 1; ++x) {
            const double r = at(x, y);
            // From an edge to the middle it grows by one a sample, and there no longer
            if (r >= kThinnest && std::hypot(at(x + 1, y) - at(x - 1, y), at(x, y + 1) - at(x, y - 1)) / 2 < .88) middles.push_back({x, y, r});
        }
    }
    std::ranges::stable_sort(middles, std::greater{}, &Middle::depth);
    struct Bar {
        int x0, y0, x1, y1;
        double radius;
    };
    std::vector<Bar> bars;
    for (const auto &m : middles) {
        const bool taken = std::ranges::any_of(bars, [&](const Bar &bar) {
            return std::hypot(m.x - std::clamp(m.x, bar.x0, bar.x1), m.y - std::clamp(m.y, bar.y0, bar.y1)) < std::sqrt(8 * m.depth * kDent);
        });
        if (taken) continue;
        // As far as a bar as thick as here fits in
        const auto reach = [&](int dx, int dy) {
            Bar bar{m.x, m.y, m.x, m.y, m.depth};
            const auto fits = [&](int x, int y) { return x >= 0 && y >= 0 && x < mask.width && y < mask.height && at(x, y) >= m.depth - kSlack; };
            while (fits(bar.x0 - dx, bar.y0 - dy)) bar.x0 -= dx, bar.y0 -= dy;
            while (fits(bar.x1 + dx, bar.y1 + dy)) bar.x1 += dx, bar.y1 += dy;
            return bar;
        };
        const auto across = reach(1, 0), down = reach(0, 1);
        bars.push_back(across.x1 - across.x0 > down.y1 - down.y0 ? across : down);
    }
    std::vector<ClockPiece> pieces;
    for (const auto &bar : bars) {
        const double r = bar.radius - .5; // to the edge of that sample, not its middle
        pieces.push_back({(bar.x0 + .5 - r) / kFine, (bar.y0 + .5 - r) / kFine, (bar.x1 - bar.x0 + 2 * r) / kFine, (bar.y1 - bar.y0 + 2 * r) / kFine});
    }
    return pieces;
}

} // namespace

ClockMask clockMask(char character) {
    const auto &all = metrics();
    const char text[] = {character, 0};
    const bool colon = character == ':';
    const double cell = colon ? all.colonCell : all.cell;
    ClockMask mask;
    mask.width = int(std::ceil(cell)), mask.height = int(std::ceil(all.zero.height + 2 * kMargin * kFine));
    const Surface surface(cairo_image_surface_create(CAIRO_FORMAT_A8, mask.width, mask.height));
    const Context context(cairo_create(surface.get()));
    cairo_t *cr = context.get();
    selectFont(cr, kPointSize * kFine);
    const auto extents = extentsOf(cr, text);
    // The colon's font position is for lower case: center it on the digits.
    const double lift = colon ? all.zero.y_bearing + all.zero.height / 2 - (all.colon.y_bearing + all.colon.height / 2) : 0;
    cairo_move_to(cr, (cell - extents.width) / 2 - extents.x_bearing, kMargin * kFine - all.zero.y_bearing + lift);
    cairo_text_path(cr, text);
    roundCorners(cr, kCorner * kFine);
    cairo_fill(cr);
    cairo_surface_flush(surface.get());
    const auto *data = cairo_image_surface_get_data(surface.get());
    const size_t stride = size_t(cairo_image_surface_get_stride(surface.get()));
    mask.inside.resize(size_t(mask.width) * size_t(mask.height));
    for (size_t y = 0; y < size_t(mask.height); ++y) {
        for (size_t x = 0; x < size_t(mask.width); ++x) mask.inside[y * size_t(mask.width) + x] = data[y * stride + x] >= 128;
    }
    return mask;
}

std::vector<ClockPiece> inRounds(const std::vector<ClockPiece> &pieces, double apart) {
    std::vector<std::vector<ClockPiece>> rounds;
    for (const auto &piece : pieces) {
        const auto free = [&](const std::vector<ClockPiece> &round) {
            return std::ranges::none_of(round, [&](const ClockPiece &other) {
                return piece.x < other.x + other.width + apart && other.x < piece.x + piece.width + apart &&
                       piece.y < other.y + other.height + apart && other.y < piece.y + piece.height + apart;
            });
        };
        const auto round = std::ranges::find_if(rounds, free);
        (round == rounds.end() ? rounds.emplace_back() : *round).push_back(piece);
    }
    std::vector<ClockPiece> ordered;
    ordered.reserve(pieces.size());
    for (const auto &round : rounds) ordered.insert(ordered.end(), round.begin(), round.end());
    return ordered;
}

ClockShape clockShape(const std::string &time) {
    static std::mutex tracing;
    static std::map<char, std::vector<ClockPiece>> traced; // it is the same few digits all day
    const std::lock_guard lock(tracing);
    const auto &all = metrics();
    ClockShape shape;
    shape.height = all.zero.height / kFine + 2 * kMargin;
    for (const char c : time) {
        auto found = traced.find(c);
        if (found == traced.end()) found = traced.emplace(c, trace(c)).first;
        for (auto piece : found->second) {
            shape.stroke = std::max(shape.stroke, 2 * piece.radius());
            piece.x += shape.width;
            shape.pieces.push_back(piece);
        }
        shape.width += (c == ':' ? all.colonCell : all.cell) / kFine;
    }
    return shape;
}

} // namespace os_lock
