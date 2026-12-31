#include "clock_view.hpp"

#include "Scene/ImageContent.h"
#include "view_helpers.hpp"

#include <cairo-ft.h>
#include <fontconfig/fontconfig.h>

#include <algorithm>
#include <cmath>

namespace os_lock {
namespace {

constexpr double kPointSize = 112;
constexpr double kDateHeight = 28;
constexpr double kCorner = 2.5; // how much of either edge a corner loses
constexpr double kOpacity = 0.80; // flat, and the silk is seen through it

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

struct ClockMetrics {
    double pixelSize = 0;
    double cell = 0;
    double colonCell = 0;
    cairo_text_extents_t zero{};
    cairo_text_extents_t colon{};
};

const ClockMetrics &metricsFor(double pixelSize) {
    static ClockMetrics cached;
    if (cached.pixelSize == pixelSize) return cached;

    Surface probe(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1));
    Context measure(cairo_create(probe.get()));
    selectFont(measure.get(), pixelSize);
    double cell = 0;
    for (char digit = '0'; digit <= '9'; ++digit) {
        const char text[] = {digit, 0};
        cell = std::max(cell, extentsOf(measure.get(), text).x_advance);
    }
    cached.pixelSize = pixelSize;
    cached.cell = cell * 0.95; // display sizes want tighter spacing
    cached.zero = extentsOf(measure.get(), "0");
    cached.colon = extentsOf(measure.get(), ":");
    cached.colonCell = cached.colon.x_advance * 0.9;
    return cached;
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

struct ClockLayout {
    int width = 0, height = 0;
    double margin = 0;
};

ClockLayout layoutFor(const std::string &time, const ClockMetrics &metrics, double scale) {
    double width = 0;
    for (const char c : time) width += c == ':' ? metrics.colonCell : metrics.cell;
    const double margin = std::ceil(2 * scale);
    return {
        .width = int(std::ceil(width + 2 * margin)),
        .height = int(std::ceil(metrics.zero.height + 2 * margin)),
        .margin = margin,
    };
}

void drawClock(uint8_t *data, int width, int height, int stride, const std::string &time,
               const ClockMetrics &metrics, double margin, double size, double scale) {
    Surface surface(cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, width, height, stride));
    Context context(cairo_create(surface.get()));
    cairo_t *cr = context.get();
    selectFont(cr, size);

    const double baseline = margin - metrics.zero.y_bearing;
    double x = margin;
    for (const char c : time) {
        const char text[] = {c, 0};
        const auto extents = extentsOf(cr, text);
        const double cellWidth = c == ':' ? metrics.colonCell : metrics.cell;
        // The colon's font position is for lower case: center it on the digits.
        const double lift = c == ':' ? metrics.zero.y_bearing + metrics.zero.height / 2 -
                                           (metrics.colon.y_bearing + metrics.colon.height / 2)
                                     : 0;
        cairo_move_to(cr, x + (cellWidth - extents.width) / 2 - extents.x_bearing, baseline + lift);
        cairo_text_path(cr, text);
        x += cellWidth;
    }

    roundCorners(cr, kCorner * scale);
    cairo_set_source_rgba(cr, 1, 1, 1, kOpacity);
    cairo_fill(cr);
    cairo_surface_flush(surface.get());
}

// Rasterizes on demand straight into the renderer's upload buffer without retaining a duplicate CPU bitmap.
class ClockSource final : public ipr::ImageSource {
public:
    ClockSource(std::string time, double pointSize, double scale)
        : time_(std::move(time)), pointSize_(pointSize), scale_(scale) {
        const auto &metrics = metricsFor(pointSize_ * scale_);
        layout_ = layoutFor(time_, metrics, scale_);
    }
    ipr::Size pixelSize() const override { return {double(layout_.width), double(layout_.height)}; }
    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(layout_.width) || height < size_t(layout_.height)) return false;
        pixels.assign(width * height * 4, 0);
        const double size = pointSize_ * scale_;
        const auto &metrics = metricsFor(size);
        drawClock(pixels.data(), layout_.width, layout_.height, int(width * 4), time_, metrics, layout_.margin, size, scale_);
        return true;
    }

private:
    std::string time_;
    double pointSize_, scale_;
    ClockLayout layout_;
};

} // namespace

ClockPicture renderClock(const std::string &time, double pointSize, double scale) {
    const double size = pointSize * scale;
    const auto &metrics = metricsFor(size);
    const auto layout = layoutFor(time, metrics, scale);
    ClockPicture picture;
    picture.width = layout.width;
    picture.height = layout.height;
    picture.pixels.assign(size_t(picture.width) * size_t(picture.height) * 4, 0);
    drawClock(picture.pixels.data(), picture.width, picture.height, picture.width * 4, time, metrics, layout.margin, size, scale);
    return picture;
}

ClockView::ClockView() {
    setUserInteractionEnabled(false);
    date_ = makeLabel(
        20, uiui::FontWeight::Semibold,
        ShellPalette::secondary,
        uiui::TextAlignment::Center
    );
    digits_->setContentGravity(ipr::ContentGravity::Center);
}

void ClockView::assemble() {
    addSubview(date_);
    addSubview(digits_);
}

void ClockView::setTime(const std::string &date, const std::string &time) {
    if (date != date_->text()) date_->setText(date);
    if (time == time_) return;
    time_ = time;
    setNeedsLayout();
}

void ClockView::layoutSubviews() {
    const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
    const double width = bounds().size.width;
    date_->setFrame(snapped({0, 0, width, kDateHeight}, *this));
    addSoftShadow(*date_, 6, 1, 0.30f);
    addSoftShadow(*digits_, 16, 5, 0.12f);
    if (time_ != drawnTime_ || scale != drawnScale_) {
        drawnTime_ = time_;
        drawnScale_ = scale;
        digits_->setImage(uiui::Image::fromSource(
            std::make_shared<ClockSource>(time_, kPointSize, scale), scale
        ));
    }
    if (const auto &image = digits_->image()) {
        const auto size = image->size();
        digits_->setFrame(snapped({(width - size.width) / 2, kDateHeight + 14, size.width, size.height}, *this));
    }
}

void ClockView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    setNeedsLayout();
}

} // namespace os_lock
