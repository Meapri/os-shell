#include "clock_shape.hpp"

#include <cairo-ft.h>
#include <fontconfig/fontconfig.h>

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>

namespace os_lock {
namespace {

constexpr double kPointSize = 112;
constexpr double kCorner = 1.8; // how much of either edge a corner loses
constexpr double kFine = ClockMask::kFine;
constexpr double kMargin = 2;
constexpr double kDot = 1.16; // of a stroke: a dot of the colon looks smaller than it is
// Between two digits, and a digit and the colon, by the height of a digit: how much air there is on average, where none deeper
// than kAirDepth counts. So a 1 or a 7 moves up to its neighbour, and no two strokes come too close.
constexpr double kAir = 0.185, kAirColon = 0.175, kAirDepth = 0.24, kAirLeast = 0.1;

template <typename T, void (*release)(T *)> struct Release {
    void operator()(T *object) const { release(object); }
};
using Surface = std::unique_ptr<cairo_surface_t, Release<cairo_surface_t, cairo_surface_destroy>>;
using Context = std::unique_ptr<cairo_t, Release<cairo_t, cairo_destroy>>;

// Resolve Pretendard SemiBold via Fontconfig once per process instead of on every render/minute tick.
cairo_font_face_t *clockFontFace() {
    static struct CachedFace {
        cairo_font_face_t *face = nullptr;
        CachedFace() {
            FcPattern *wanted = FcPatternCreate();
            FcPatternAddString(wanted, FC_FAMILY, reinterpret_cast<const FcChar8 *>("Pretendard"));
            FcPatternAddInteger(wanted, FC_WEIGHT, FC_WEIGHT_DEMIBOLD);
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
double dot(Point a, Point b) { return a.x * b.x + a.y * b.y; }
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

// Takes the sharp corners off the current path, as the digits of a phone's lock screen have none. Where two strokes meet they stay.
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
            // Turns by more than 26 degrees, and outwards: a font's outlines have the inside on their right, on the screen
            sharp[i] = dot(in, out) < 0.9 * length(in) * length(out) && in.x * out.y - in.y * out.x > 0;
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

struct Zero {
    double top = 0, height = 0;
};
// The height of all digits, in samples
const Zero &zero() {
    static const Zero shared = [] {
        const Surface probe(cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1));
        const Context measure(cairo_create(probe.get()));
        selectFont(measure.get(), kPointSize * kFine);
        const auto all = extentsOf(measure.get(), "0");
        return Zero{all.y_bearing, all.height};
    }();
    return shared;
}

// The outline of one digit, kMargin from the left and the top, in samples. Returns how wide it is.
struct CachedOutline {
    Path path;
    double width = 0;
};

// Build and cache the rounded vector outline once per glyph so minute ticks replay the path directly without
// re-running Fontconfig/Cairo text_path and de Casteljau corner rounding.
const CachedOutline &cachedOutlineOf(char character, double stroke) {
    static std::mutex mutex;
    static std::map<std::pair<char, int>, CachedOutline> cache;
    const int strokeKey = character == ':' ? int(std::lround(stroke * 1000.0)) : 0;
    const std::lock_guard lock(mutex);
    if (const auto found = cache.find({character, strokeKey}); found != cache.end()) return found->second;

    const Surface probe(cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1));
    const Context cr(cairo_create(probe.get()));
    const auto &all = zero();
    double width = 0;
    if (character == ':') {
        const double radius = kDot * stroke / 2 * kFine;
        for (const double share : {0.25, 0.75}) {
            cairo_new_sub_path(cr.get());
            cairo_arc(cr.get(), kMargin * kFine + radius, kMargin * kFine + share * all.height, radius, 0, 2 * M_PI);
        }
        width = 2 * radius + 2 * kMargin * kFine;
    } else {
        const char text[] = {character, 0};
        selectFont(cr.get(), kPointSize * kFine);
        const auto extents = extentsOf(cr.get(), text);
        cairo_move_to(cr.get(), kMargin * kFine - extents.x_bearing, kMargin * kFine - all.top);
        cairo_text_path(cr.get(), text);
        roundCorners(cr.get(), kCorner * kFine);
        width = extents.width + 2 * kMargin * kFine;
    }
    return cache.emplace(std::pair{character, strokeKey}, CachedOutline{Path(cairo_copy_path(cr.get())), width}).first->second;
}

double outlineOf(cairo_t *cr, char character, double stroke) {
    const auto &cached = cachedOutlineOf(character, stroke);
    cairo_append_path(cr, cached.path.get());
    return cached.width;
}

// A point of the outline, in points, the way into the digit from there, and the largest circle inside that touches it
struct Edge {
    Point at, in, middle, across; // `across`: where the circle touches the other side
    double radius = 0;
};

// Samples the rounded glyph outline without computing O(N^2) medial-axis radii (used by both solid metrics and edgesOf).
std::vector<Edge> outlineSamplesOf(char character) {
    constexpr double kStep = .9;
    const auto &cached = cachedOutlineOf(character, 0);
    const auto *path = cached.path.get();
    std::vector<Edge> edges;
    Point at, start;
    const auto follow = [&](const Curve &s) {
        const double chord = length(s.b - s.a) + length(s.c - s.b) + length(s.d - s.c);
        const int count = std::max(1, int(std::ceil(chord / kFine / kStep)));
        for (int i = 0; i < count; ++i) {
            const double t = double(i) / count; // the corners, too: nothing may reach over them
            const auto rest = after(s, t);
            const auto way = rest.b - rest.a;
            const double size = length(way);
            if (size > 1e-9) edges.push_back({{rest.a.x / kFine, rest.a.y / kFine}, {-way.y / size, way.x / size}, {}, {}, 0});
        }
    };
    for (int i = 0; i < path->num_data; i += path->data[i].header.length) {
        const auto *data = &path->data[i];
        const auto point = [data](int index) { return Point{data[index].point.x, data[index].point.y}; };
        const auto lineTo = [&](Point to) {
            if (length(to - at) > 1e-3) follow({at, between(at, to, 1 / 3.), between(at, to, 2 / 3.), to});
            at = to;
        };
        switch (data->header.type) {
        case CAIRO_PATH_MOVE_TO: start = at = point(1); break;
        case CAIRO_PATH_LINE_TO: lineTo(point(1)); break;
        case CAIRO_PATH_CURVE_TO: follow({at, point(1), point(2), point(3)}), at = point(3); break;
        case CAIRO_PATH_CLOSE_PATH: lineTo(start); break;
        }
    }
    return edges;
}

std::vector<Edge> edgesOf(char character) {
    auto edges = outlineSamplesOf(character);
    for (auto &edge : edges) {
        double radius = 1e9;
        for (const auto &other : edges) {
            const auto to = other.at - edge.at;
            const double ahead = dot(to, edge.in), far = dot(to, to);
            // Its neighbours on the curve say nothing that is exact
            if (ahead > 1e-3 && far > .5 && far < 2 * radius * ahead) radius = far / (2 * ahead), edge.across = other.at;
        }
        edge.radius = radius;
        edge.middle = {edge.at.x + edge.in.x * radius, edge.at.y + edge.in.y * radius};
    }
    return edges;
}

// The fewest bars that lie along all of the edge, each as large as fits in
std::vector<ClockPiece> trace(const std::vector<Edge> &edges) {
    constexpr size_t kFew = 1; // samples that are not worth a bar
    constexpr double kLoose = .05; // how far a bar may miss the edge, either way
    constexpr double kTurned = .993; // and the cosine of how far it may be turned from it
    constexpr size_t kMost = 1024; // samples of one digit, twice: of its edge and of the middle of its strokes
    using Along = std::bitset<2 * kMost>;
    const size_t count = std::min(edges.size(), kMost);
    struct Candidate {
        ClockPiece piece;
        Along along;
        size_t gain; // at most
    };
    std::vector<Candidate> candidates;
    const auto consider = [&](const Edge &from, Point along, double corner) {
        const double size = length(along), half = from.radius;
        if (size < 1e-6) return;
        along = {along.x / size, along.y / size};
        // How far it goes either way before an edge is in it
        double ahead = 1e9, behind = 1e9;
        for (size_t i = 0; i < count; ++i) {
            const auto to = edges[i].at - from.middle;
            const double s = dot(to, along), t = std::abs(to.y * along.x - to.x * along.y);
            if (t >= half - kLoose) continue;
            const double over = std::max(0.0, t - (half - corner)), inner = corner - kLoose;
            const double end = std::abs(s) + corner - std::sqrt(std::max(0.0, inner * inner - over * over));
            (s > 0 ? ahead : behind) = std::min(s > 0 ? ahead : behind, end);
        }
        if (ahead > 1e8 || behind > 1e8 || ahead + behind < 2 * half - .01) return; // the same bar, seen from its side
        const double shift = (ahead - behind) / 2;
        Candidate made{{from.middle.x + along.x * shift, from.middle.y + along.y * shift, ahead + behind, 2 * half, corner,
                        std::atan2(along.y, along.x)}, {}, 2 * kMost};
        const double straight = (ahead + behind) / 2 - corner, flat = half - corner;
        for (size_t i = 0; i < count; ++i) {
            const auto local = [&](Point p) {
                const Point to{p.x - made.piece.x, p.y - made.piece.y};
                return Point{dot(to, along), to.y * along.x - to.x * along.y};
            };
            const auto p = local(edges[i].at);
            const double dx = std::abs(p.x) - straight, dy = std::abs(p.y) - flat;
            const Point out{std::max(dx, 0.0), std::max(dy, 0.0)};
            const double beyond = length(out);
            if (std::abs(beyond + std::min(std::max(dx, dy), 0.0) - corner) < kLoose) {
                const Point in{dot(edges[i].in, along), edges[i].in.y * along.x - edges[i].in.x * along.y};
                const Point way = beyond > 1e-6 ? Point{std::copysign(out.x, p.x) / beyond, std::copysign(out.y, p.y) / beyond}
                                  : dx > dy     ? Point{std::copysign(1, p.x), 0}
                                                : Point{0, std::copysign(1, p.y)};
                if (-dot(in, way) > kTurned) made.along.set(i);
            }
            const auto m = local(edges[i].middle);
            const double mx = std::abs(m.x) - straight, my = std::abs(m.y) - flat;
            const double depth = corner - std::hypot(std::max(mx, 0.0), std::max(my, 0.0)) - std::min(std::max(mx, my), 0.0);
            if (depth > edges[i].radius - .7) made.along.set(kMost + i);
        }
        candidates.push_back(made);
    };
    for (size_t i = 0; i < count; i += 2) {
        const auto &edge = edges[i];
        if (edge.radius > 40) continue;
        const Point tangent{edge.in.y, -edge.in.x}, apart = edge.across - edge.at, axis{apart.y, -apart.x};
        const bool bent = std::abs(dot(apart, tangent)) > .03 * length(apart); // the other side goes another way
        for (const double corner : {edge.radius, kCorner * .85}) {
            if (corner > edge.radius) continue;
            consider(edge, tangent, corner);
            if (bent) consider(edge, axis, corner);
        }
    }
    std::vector<const Candidate *> taken;
    for (Along left = Along().set();;) {
        Candidate *best = nullptr;
        size_t most = kFew;
        for (auto &candidate : candidates) {
            if (candidate.gain <= most) continue; // it only gets less
            candidate.gain = (candidate.along & left).count();
            if (candidate.gain > most) most = candidate.gain, best = &candidate;
        }
        if (!best) break;
        left &= ~best->along;
        taken.push_back(best);
    }
    // Later ones may have made an earlier one needless
    std::vector<ClockPiece> pieces;
    for (size_t i = 0; i < taken.size(); ++i) {
        Along others;
        for (size_t k = 0; k < taken.size(); ++k) {
            if (k != i && taken[k]) others |= taken[k]->along;
        }
        if ((taken[i]->along & ~others).count() > kFew) pieces.push_back(taken[i]->piece);
        else taken[i] = nullptr;
    }
    return pieces;
}

struct Digit {
    std::vector<ClockPiece> pieces; // kMargin from the left
    double width = 0; // without any margin
    std::vector<double> left, right; // how much air there is on either side, in rows of a point
};
constexpr double kAlone = 1e3; // no edge in this row

Digit digitOf(char character, double stroke) {
    const double height = zero().height / kFine;
    Digit digit;
    digit.left.assign(size_t(std::ceil(height)) + 1, kAlone);
    digit.right = digit.left;
    const auto seen = [&](double x, double y) {
        const auto row = size_t(std::clamp(y - kMargin, 0.0, double(digit.left.size() - 1)));
        digit.left[row] = std::min(digit.left[row], x - kMargin);
        digit.right[row] = std::min(digit.right[row], digit.width + kMargin - x);
    };
    if (character == ':') {
        digit.width = kDot * stroke;
        for (const double share : {0.25, 0.75}) {
            const double y = kMargin + share * height, r = digit.width / 2;
            digit.pieces.push_back({kMargin + r, y, 2 * r, 2 * r, r, 0});
            for (double a = 0; a < 2 * M_PI; a += .03) seen(kMargin + r + r * std::cos(a), y + r * std::sin(a));
        }
        return digit;
    }
    const auto edges = edgesOf(character);
    for (const auto &edge : edges) digit.width = std::max(digit.width, edge.at.x - kMargin);
    for (const auto &edge : edges) seen(edge.at.x, edge.at.y);
    digit.pieces = trace(edges);
    return digit;
}

// How far the right one begins after the left one ends
double airBetween(const Digit &left, const Digit &right, double height, double wanted) {
    const double deepest = kAirDepth * height;
    const auto least = [&] {
        double nearest = kAlone;
        for (size_t i = 0; i < left.right.size(); ++i) nearest = std::min(nearest, left.right[i] + right.left[i]);
        return kAirLeast * height - nearest;
    }();
    double low = std::min(0.0, least), high = deepest;
    for (int i = 0; i < 24; ++i) {
        const double tried = (low + high) / 2;
        double air = 0;
        for (size_t row = 0; row < left.right.size(); ++row) air += std::min(deepest, left.right[row] + right.left[row] + tried);
        (air < wanted * height * double(left.right.size()) ? low : high) = tried;
    }
    return std::max(low, least);
}

// The stem of the 1: every stroke of a digit is about as thick
double strokeOf(const std::vector<Edge> &one) {
    std::vector<double> all;
    for (const auto &edge : one) all.push_back(2 * edge.radius);
    if (all.empty()) return kPointSize / 10; // a font without digits: the lock screen has to come all the same
    std::ranges::nth_element(all, all.begin() + long(all.size() / 2));
    return all[all.size() / 2];
}
double clockStroke() {
    static const double shared = strokeOf(edgesOf('1'));
    return shared;
}

} // namespace

double ClockPiece::distance(double px, double py) const {
    const double c = std::cos(angle), s = std::sin(angle);
    const double dx = std::abs((px - x) * c + (py - y) * s) - (length / 2 - corner), dy = std::abs((py - y) * c - (px - x) * s) - (thickness / 2 - corner);
    return std::hypot(std::max(dx, 0.0), std::max(dy, 0.0)) + std::min(std::max(dx, dy), 0.0) - corner;
}
double ClockPiece::reachX() const {
    return (length / 2 - corner) * std::abs(std::cos(angle)) + (thickness / 2 - corner) * std::abs(std::sin(angle)) + corner;
}
double ClockPiece::reachY() const {
    return (length / 2 - corner) * std::abs(std::sin(angle)) + (thickness / 2 - corner) * std::abs(std::cos(angle)) + corner;
}

ClockMask clockMask(char character) {
    const double stroke = clockStroke();
    const auto draw = [&](cairo_surface_t *surface) {
        const Context context(cairo_create(surface));
        const double width = outlineOf(context.get(), character, stroke);
        cairo_fill(context.get());
        return width;
    };
    ClockMask mask;
    mask.width = int(std::ceil(draw(Surface(cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1)).get())));
    mask.height = int(std::ceil(zero().height + 2 * kMargin * kFine));
    const Surface surface(cairo_image_surface_create(CAIRO_FORMAT_A8, mask.width, mask.height));
    draw(surface.get());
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
                return std::abs(piece.x - other.x) < piece.reachX() + other.reachX() + apart &&
                       std::abs(piece.y - other.y) < piece.reachY() + other.reachY() + apart;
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
    static std::map<char, Digit> traced; // it is the same few digits all day
    const std::lock_guard lock(tracing);
    const double height = zero().height / kFine;
    ClockShape shape;
    shape.height = height + 2 * kMargin;
    shape.stroke = clockStroke();
    const Digit *before = nullptr;
    char last = 0;
    double end = 0;
    for (const char c : time) {
        auto found = traced.find(c);
        if (found == traced.end()) found = traced.emplace(c, digitOf(c, shape.stroke)).first;
        const auto &digit = found->second;
        const double start = before ? end + airBetween(*before, digit, height, c == ':' || last == ':' ? kAirColon : kAir) : 0;
        for (auto piece : digit.pieces) {
            piece.x += start;
            shape.pieces.push_back(piece);
        }
        end = start + digit.width;
        before = &digit, last = c;
    }
    shape.width = end + 2 * kMargin;
    return shape;
}

ClockSolidLayout clockSolidLayout(std::string_view time) {
    static std::mutex measuring;
    static std::map<char, Digit> metrics;
    const std::lock_guard lock(measuring);
    const double height = zero().height / kFine;
    ClockSolidLayout layout;
    layout.height = height + 2 * kMargin;
    layout.stroke = clockStroke();
    const auto metricOf = [&](char character) -> const Digit & {
        if (const auto found = metrics.find(character); found != metrics.end()) return found->second;
        Digit digit;
        digit.left.assign(size_t(std::ceil(height)) + 1, kAlone);
        digit.right = digit.left;
        const auto seen = [&](double x, double y) {
            const auto row = size_t(std::clamp(y - kMargin, 0.0, double(digit.left.size() - 1)));
            digit.left[row] = std::min(digit.left[row], x - kMargin);
            digit.right[row] = std::min(digit.right[row], digit.width + kMargin - x);
        };
        if (character == ':') {
            digit.width = kDot * layout.stroke;
            for (const double share : {0.25, 0.75}) {
                const double y = kMargin + share * height, r = digit.width / 2;
                for (double a = 0; a < 2 * M_PI; a += .03) seen(kMargin + r + r * std::cos(a), y + r * std::sin(a));
            }
        } else {
            const auto edges = outlineSamplesOf(character);
            for (const auto &edge : edges) digit.width = std::max(digit.width, edge.at.x - kMargin);
            for (const auto &edge : edges) seen(edge.at.x, edge.at.y);
        }
        return metrics.emplace(character, std::move(digit)).first->second;
    };
    const Digit *before = nullptr;
    char last = 0;
    double end = 0;
    for (const char c : time) {
        const auto &digit = metricOf(c);
        const double start = before ? end + airBetween(*before, digit, height, c == ':' || last == ':' ? kAirColon : kAir) : 0;
        layout.glyphs.push_back({c, start});
        end = start + digit.width;
        before = &digit, last = c;
    }
    layout.width = end + 2 * kMargin;
    return layout;
}

bool renderClockSolid(const ClockSolidLayout &layout, double scale, std::vector<uint8_t> &bgra, int width, int height, int stride) {
    if (width <= 0 || height <= 0 || stride < width * 4) return false;
    const size_t bytes = size_t(height) * size_t(stride);
    if (bgra.size() < bytes) bgra.resize(bytes);
    std::memset(bgra.data(), 0, bgra.size());
    const Surface surface(cairo_image_surface_create_for_data(bgra.data(), CAIRO_FORMAT_ARGB32, width, height, stride));
    const Context cr(cairo_create(surface.get()));
    cairo_set_antialias(cr.get(), CAIRO_ANTIALIAS_BEST);
    // Solid iOS 26 luminous white (96% white, crisp vector contours, zero glass blur)
    cairo_set_source_rgba(cr.get(), 1.0, 1.0, 1.0, 0.96);
    const double factor = scale / kFine;
    for (const auto &glyph : layout.glyphs) {
        cairo_save(cr.get());
        cairo_translate(cr.get(), glyph.x * scale, 0);
        cairo_scale(cr.get(), factor, factor);
        cairo_new_path(cr.get());
        outlineOf(cr.get(), glyph.character, layout.stroke);
        cairo_fill(cr.get());
        cairo_restore(cr.get());
    }
    cairo_surface_flush(surface.get());
    return true;
}

} // namespace os_lock
