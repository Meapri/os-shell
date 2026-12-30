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

void selectFont(cairo_t *cr, double pixelSize) {
    FcPattern *wanted = FcPatternCreate();
    FcPatternAddString(wanted, FC_FAMILY, reinterpret_cast<const FcChar8 *>("Pretendard"));
    FcPatternAddInteger(wanted, FC_WEIGHT, FC_WEIGHT_SEMIBOLD);
    FcConfigSubstitute(nullptr, wanted, FcMatchPattern);
    cairo_ft_font_options_substitute(nullptr, wanted);
    FcDefaultSubstitute(wanted);
    FcResult result;
    if (FcPattern *found = FcFontMatch(nullptr, wanted, &result)) {
        cairo_font_face_t *face = cairo_ft_font_face_create_for_pattern(found);
        cairo_set_font_face(cr, face);
        cairo_font_face_destroy(face);
        FcPatternDestroy(found);
    }
    FcPatternDestroy(wanted);
    cairo_set_font_size(cr, pixelSize);
}

cairo_text_extents_t extentsOf(cairo_t *cr, const char *text) {
    cairo_text_extents_t extents;
    cairo_text_extents(cr, text, &extents);
    return extents;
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

class PictureSource final : public ipr::ImageSource {
public:
    explicit PictureSource(ClockPicture picture) : picture_(std::move(picture)) {}
    ipr::Size pixelSize() const override { return {double(picture_.width), double(picture_.height)}; }
    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        const size_t row = size_t(picture_.width) * 4;
        if (contentSize != pixelSize() || width * 4 < row || height < size_t(picture_.height)) return false;
        pixels.assign(width * height * 4, 0);
        for (size_t y = 0; y < size_t(picture_.height); ++y) {
            std::copy_n(picture_.pixels.data() + y * row, row, pixels.data() + y * width * 4);
        }
        return true;
    }

private:
    ClockPicture picture_;
};

} // namespace

ClockPicture renderClock(const std::string &time, double pointSize, double scale, bool light) {
    const double size = pointSize * scale;
    Surface probe(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1));
    Context measure(cairo_create(probe.get()));
    selectFont(measure.get(), size);
    double cell = 0;
    for (char digit = '0'; digit <= '9'; ++digit) {
        const char text[] = {digit, 0};
        cell = std::max(cell, extentsOf(measure.get(), text).x_advance);
    }
    cell *= 0.95; // display sizes want tighter spacing
    const auto zero = extentsOf(measure.get(), "0"), colon = extentsOf(measure.get(), ":");
    const double colonCell = colon.x_advance * 0.9;
    double width = 0;
    for (const char c : time) width += c == ':' ? colonCell : cell;

    ClockPicture picture;
    const double margin = std::ceil(2 * scale);
    picture.width = int(std::ceil(width + 2 * margin));
    picture.height = int(std::ceil(zero.height + 2 * margin));
    picture.pixels.assign(size_t(picture.width) * size_t(picture.height) * 4, 0);
    Surface surface(cairo_image_surface_create_for_data(
        picture.pixels.data(), CAIRO_FORMAT_ARGB32, picture.width, picture.height, picture.width * 4
    ));
    Context context(cairo_create(surface.get()));
    cairo_t *cr = context.get();
    selectFont(cr, size);

    const double top = margin, bottom = margin + zero.height, baseline = margin - zero.y_bearing;
    double x = margin;
    for (const char c : time) {
        const char text[] = {c, 0};
        const auto extents = extentsOf(cr, text);
        const double width = c == ':' ? colonCell : cell;
        // The colon's font position is for lower case: center it on the digits.
        const double lift = c == ':' ? zero.y_bearing + zero.height / 2 - (colon.y_bearing + colon.height / 2) : 0;
        cairo_move_to(cr, x + (width - extents.width) / 2 - extents.x_bearing, baseline + lift);
        cairo_text_path(cr, text);
        x += width;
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
            std::make_shared<PictureSource>(renderClock(time_, kPointSize, scale, light)), scale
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
