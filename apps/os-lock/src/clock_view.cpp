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

template <typename T, void (*release)(T *)> struct Release {
    void operator()(T *object) const { release(object); }
};
using Surface = std::unique_ptr<cairo_surface_t, Release<cairo_surface_t, cairo_surface_destroy>>;
using Context = std::unique_ptr<cairo_t, Release<cairo_t, cairo_destroy>>;
using Pattern = std::unique_ptr<cairo_pattern_t, Release<cairo_pattern_t, cairo_pattern_destroy>>;

// Resolve Pretendard Semibold via Fontconfig once per process instead of on every render/minute tick.
cairo_font_face_t *clockFontFace() {
    static struct CachedFace {
        cairo_font_face_t *face = nullptr;
        CachedFace() {
            FcPattern *wanted = FcPatternCreate();
            FcPatternAddString(wanted, FC_FAMILY, reinterpret_cast<const FcChar8 *>("Pretendard"));
            FcPatternAddInteger(wanted, FC_WEIGHT, FC_WEIGHT_SEMIBOLD);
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

struct Stop {
    double at, white, alpha;
};
Pattern vertical(double top, double bottom, std::initializer_list<Stop> stops, bool light) {
    Pattern pattern(cairo_pattern_create_linear(0, top, 0, bottom));
    for (const auto &stop : stops) {
        // A trace of blue: smoke on the pearl silk, and light instead of gray where the dark silk shows through
        const double red = light ? stop.white : stop.white * 0.955, blue = light ? std::min(1.0, stop.white * 1.3 + 0.02) : stop.white;
        cairo_pattern_add_color_stop_rgba(pattern.get(), stop.at, red, (red + stop.white) / 2, blue, stop.alpha);
    }
    return pattern;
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
               const ClockMetrics &metrics, double margin, double size, double scale, bool light) {
    Surface surface(cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32, width, height, stride));
    Context context(cairo_create(surface.get()));
    cairo_t *cr = context.get();
    selectFont(cr, size);

    const double top = margin, bottom = margin + metrics.zero.height, baseline = margin - metrics.zero.y_bearing;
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

    // The body lets the silk through, more so towards the bottom
    const auto body = light ? vertical(top, bottom, {{0, 0.10, 0.86}, {0.55, 0.13, 0.76}, {1, 0.17, 0.66}}, true)
                            : vertical(top, bottom, {{0, 1, 0.97}, {0.45, 1, 0.88}, {1, 1, 0.76}}, false);
    cairo_set_source(cr, body.get());
    cairo_fill_preserve(cr);
    // The rim catches light above and below
    const auto rim = light ? vertical(top, bottom, {{0, 0.62, 0.62}, {0.3, 0.3, 0.10}, {0.7, 0.3, 0.06}, {1, 0.7, 0.46}}, true)
                           : vertical(top, bottom, {{0, 1, 1}, {0.35, 1, 0.45}, {0.7, 1, 0.35}, {1, 1, 0.95}}, false);
    cairo_clip_preserve(cr);
    cairo_set_source(cr, rim.get());
    cairo_set_line_width(cr, 2 * 1.1 * scale); // half of it is clipped away
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_stroke(cr);
    cairo_surface_flush(surface.get());
}

// Rasterizes on demand straight into the renderer's upload buffer without retaining a duplicate CPU bitmap.
class ClockSource final : public ipr::ImageSource {
public:
    ClockSource(std::string time, double pointSize, double scale, bool light)
        : time_(std::move(time)), pointSize_(pointSize), scale_(scale), light_(light) {
        const auto &metrics = metricsFor(pointSize_ * scale_);
        layout_ = layoutFor(time_, metrics, scale_);
    }
    ipr::Size pixelSize() const override { return {double(layout_.width), double(layout_.height)}; }
    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        if (contentSize != pixelSize() || width < size_t(layout_.width) || height < size_t(layout_.height)) return false;
        pixels.assign(width * height * 4, 0);
        const double size = pointSize_ * scale_;
        const auto &metrics = metricsFor(size);
        drawClock(pixels.data(), layout_.width, layout_.height, int(width * 4), time_, metrics, layout_.margin, size, scale_, light_);
        return true;
    }

private:
    std::string time_;
    double pointSize_, scale_;
    bool light_;
    ClockLayout layout_;
};

} // namespace

ClockPicture renderClock(const std::string &time, double pointSize, double scale, bool light) {
    const double size = pointSize * scale;
    const auto &metrics = metricsFor(size);
    const auto layout = layoutFor(time, metrics, scale);
    ClockPicture picture;
    picture.width = layout.width;
    picture.height = layout.height;
    picture.pixels.assign(size_t(picture.width) * size_t(picture.height) * 4, 0);
    drawClock(picture.pixels.data(), picture.width, picture.height, picture.width * 4, time, metrics, layout.margin, size, scale, light);
    return picture;
}

ClockView::ClockView() {
    setUserInteractionEnabled(false);
    date_ = makeLabel(
        20, uiui::FontWeight::Medium,
        [](bool light) { return light ? uiui::Color(0.08f, 0.09f, 0.13f, 0.82f) : uiui::Color(1, 1, 1, 0.88f); },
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
    const bool light = traitCollection().userInterfaceStyle != uiui::UserInterfaceStyle::Dark;
    const double width = bounds().size.width;
    date_->setFrame(snapped({0, 0, width, kDateHeight}, *this));
    addSoftShadow(*date_, 6, 1, light ? 0.0f : 0.30f);
    addSoftShadow(*digits_, 16, 5, light ? 0.10f : 0.28f);
    if (time_ != drawnTime_ || scale != drawnScale_ || light != drawnLight_) {
        drawnTime_ = time_;
        drawnScale_ = scale;
        drawnLight_ = light;
        digits_->setImage(uiui::Image::fromSource(
            std::make_shared<ClockSource>(time_, kPointSize, scale, light), scale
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
