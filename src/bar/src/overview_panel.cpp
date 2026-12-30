// The open windows, by what is in them: one sheet of glass, their pictures and their names (Win+Tab).
#include "os_shell/bar/overview_panel.hpp"

#include "ui.hpp"

#include "Scene/ImageContent.h"
#include "UiUi/Controllers/ViewController.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Menus/Action/Action.h"
#include "UiUi/Menus/ContextMenuInteraction/ContextMenuInteraction.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/ScrollView/ScrollView.h"
#include "UiUi/Views/SegmentedControl/SegmentedControl.h"
#include "UiUi/VisualEffects/GlassEffect.h"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <string_view>
#include <utility>

namespace os_shell::bar {
namespace {

using namespace uiui;
using os_services::HyprWindow;
using os_services::kUserWorkspaces;

constexpr double kCardWidth = 1120, kCardHeight = 648, kCardRadius = 36, kAround = 64;
constexpr double kPad = 32, kHeader = 48, kBelowHeader = 16;
constexpr double kCaption = 44, kGutter = 20, kPicture = 16, kIcon = 18;
constexpr double kReach = 8; // of the scrolling area beyond the grid: the line around a picture and the way under the header
constexpr double kPreviewMaxWidth = 620, kPreviewMaxHeight = 476;
constexpr double kDot = 4, kDotRoom = 8;

// ---- Color ----

// Named after what lies below the letters: the first for a light ground, the second for a dark one.
Color tone(unsigned onLight, unsigned onDark, float lightAlpha = 1, float darkAlpha = 1) {
    return Color::dynamic([=](const TraitCollection &traits) {
        const bool dark = traits.userInterfaceStyle == UserInterfaceStyle::Dark;
        const unsigned rgb = dark ? onDark : onLight;
        return Color((rgb >> 16) / 255.f, (rgb >> 8 & 255) / 255.f, (rgb & 255) / 255.f, dark ? darkAlpha : lightAlpha);
    });
}

const auto kInk = tone(0x201b18, 0xfff9f1);
const auto kSub = tone(0x483c35, 0xe9dbcd);
const auto kPoint = tone(0x8d3c1c, 0xffc297);
const auto kSupport = tone(0xe6dccd, 0x413933);

// ---- Letters on glass ----

Font pretendard(double points, FontWeight weight) {
    const char *face = weight == FontWeight::Semibold ? "Pretendard-SemiBold" : weight == FontWeight::Medium ? "Pretendard-Medium" : "Pretendard-Regular";
    return Font::named(face, points).value_or(Font::systemFont(points, weight));
}

// Pixels that are made once and never change
class Pixels final : public ipr::ImageSource {
    public:
    Pixels(size_t width, size_t height, std::vector<uint8_t> bgra) : width_(width), height_(height), bgra_(std::move(bgra)) {}
    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool rasterize(size_t width, size_t height, ipr::Size size, std::vector<uint8_t> &out) const override {
        if (size != pixelSize() || width < width_ || height < height_) {
            return false;
        }
        out.assign(width * height * 4, 0);
        for (size_t y = 0; y < height_; ++y) {
            std::copy_n(&bgra_[y * width_ * 4], width_ * 4, &out[y * width * 4]);
        }
        return true;
    }

    private:
    size_t width_, height_;
    std::vector<uint8_t> bgra_;
};

// No fill lies on the glass, so nothing says how light the ground of a letter is. What does is the letter's own shape,
// one physical pixel wider, in the opposite tone. Made of the very pixels the letter is drawn with, it cannot be off.
constexpr size_t kHaloPad = 2;
std::vector<uint8_t> halo(const std::vector<uint8_t> &pixels, size_t width, size_t height) {
    const size_t wide = width + 2 * kHaloPad, tall = height + 2 * kHaloPad;
    const auto coverage = [&](size_t x, size_t y) {
        return x < kHaloPad || y < kHaloPad || x >= width + kHaloPad || y >= height + kHaloPad
                   ? 0
                   : int(pixels[((y - kHaloPad) * width + x - kHaloPad) * 4 + 3]);
    };
    std::vector<uint8_t> out(wide * tall * 4);
    for (size_t y = 1; y + 1 < tall; ++y) {
        for (size_t x = 1; x + 1 < wide; ++x) {
            const int straight = std::max({coverage(x, y), coverage(x - 1, y), coverage(x + 1, y), coverage(x, y - 1), coverage(x, y + 1)});
            const int across = std::max({coverage(x - 1, y - 1), coverage(x + 1, y - 1), coverage(x - 1, y + 1), coverage(x + 1, y + 1)});
            std::fill_n(&out[(y * wide + x) * 4], 4, uint8_t(std::max(straight, across * 7 / 10)));
        }
    }
    return out;
}

bool draw(const ipr::ImageSource &source, std::vector<uint8_t> &pixels, size_t &width, size_t &height) {
    width = size_t(std::lround(source.pixelSize().width));
    height = size_t(std::lround(source.pixelSize().height));
    return width > 0 && height > 0 && source.rasterize(width, height, source.pixelSize(), pixels);
}

std::shared_ptr<const Image> haloOf(const std::shared_ptr<const ipr::ImageSource> &source, double scale) {
    std::vector<uint8_t> pixels;
    size_t width = 0, height = 0;
    if (!source || !draw(*source, pixels, width, height)) {
        return nullptr;
    }
    return Image::fromSource(std::make_shared<Pixels>(width + 2 * kHaloPad, height + 2 * kHaloPad, halo(pixels, width, height)), scale)
        ->withRenderingMode(ImageRenderingMode::AlwaysTemplate);
}

// A Label with its support below it
class Words final : public View {
    public:
    static std::shared_ptr<Words> create(double points, FontWeight weight, const Color &color, TextAlignment alignment = TextAlignment::Left) {
        auto view = std::make_shared<Words>();
        view->setUserInteractionEnabled(false);
        view->support_->setTintColor(kSupport);
        view->label_->setFont(pretendard(points, weight));
        view->label_->setTextColor(color);
        view->label_->setTextAlignment(alignment);
        view->addSubview(view->support_);
        view->addSubview(view->label_);
        return view;
    }
    void setText(const std::string &text) {
        if (label_->text() != text) {
            label_->setText(text);
            changed();
        }
    }
    void setWeight(FontWeight weight) {
        if (auto font = pretendard(label_->font().pointSize(), weight); !(font == label_->font())) {
            label_->setFont(std::move(font));
            changed();
        }
    }
    // The support has the shape only, so a new color leaves it alone
    void setColor(const Color &color) {
        if (!(label_->textColor() == color)) {
            label_->setTextColor(color);
        }
    }
    const std::string &text() const { return label_->text(); }
    double width() const { return label_->text().empty() ? 0 : ui::snapUp(label_->intrinsicContentSize().width); }
    // In a view of this height, where Label centers the line on whole pixels
    double baseline(double height) const {
        return ui::snap((height - ui::snapUp(label_->intrinsicContentSize().height)) / 2) + label_->firstBaselineOffsetFromTop();
    }

    protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        const auto size = bounds().size;
        ui::place(*label_, {0, 0, size.width, size.height});
        const double scale = ui::displayScale(), pad = kHaloPad / scale;
        if (stale_ || size != size_ || scale != scale_) {
            stale_ = false;
            size_ = size;
            scale_ = scale;
            label_->layoutIfNeeded();
            const auto content = std::dynamic_pointer_cast<ipr::ImageContent>(label_->layer()->content());
            support_->setImage(content ? haloOf(content->source(), scale) : nullptr);
        }
        if (const auto &image = support_->image()) {
            ui::place(*support_, {-pad, -pad, image->size().width, image->size().height});
        }
    }

    private:
    void changed() {
        stale_ = true;
        setNeedsLayout();
    }
    std::shared_ptr<Label> label_ = std::make_shared<Label>();
    std::shared_ptr<ImageView> support_ = std::make_shared<ImageView>();
    ipr::Size size_{};
    double scale_ = 0;
    bool stale_ = true;
};

// The text of a segment as a picture: the control's own label takes neither these inks nor a support
std::shared_ptr<const Image> segmentPicture(const std::string &text, const TraitCollection &traits) {
    const double scale = ui::displayScale();
    const auto layout = StringLayout::create(AttributedString(text, {.font = pretendard(14, FontWeight::Medium), .foregroundColor = kInk, .paragraphStyle = {}}), traits);
    const auto image = layout ? layout->image({ui::snapUp(layout->size().width), ui::snapUp(layout->size().height)}, scale) : nullptr;
    std::vector<uint8_t> letters;
    size_t width = 0, height = 0;
    if (!image || !draw(*image->source(), letters, width, height)) {
        return nullptr;
    }
    auto pixels = halo(letters, width, height);
    const size_t wide = width + 2 * kHaloPad, tall = height + 2 * kHaloPad;
    const auto support = kSupport.components(traits);
    const float below[4] = {support.blue, support.green, support.red, 1};
    for (size_t y = 0; y < tall; ++y) {
        for (size_t x = 0; x < wide; ++x) {
            uint8_t *out = &pixels[(y * wide + x) * 4];
            const bool inside = x >= kHaloPad && y >= kHaloPad && x < width + kHaloPad && y < height + kHaloPad;
            const uint8_t *in = inside ? &letters[((y - kHaloPad) * width + x - kHaloPad) * 4] : nullptr;
            const float cover = out[3], left = in ? 1 - in[3] / 255.f : 1;
            for (int channel = 0; channel < 4; ++channel) {
                out[channel] = uint8_t(std::lround(std::min(255.f, cover * below[channel] * left + (in ? in[channel] : 0))));
            }
        }
    }
    return Image::fromSource(std::make_shared<Pixels>(wide, tall, std::move(pixels)), scale)->withRenderingMode(ImageRenderingMode::AlwaysOriginal);
}

// Tells when the ground turns from light to dark
class Sheet final : public View {
    public:
    std::function<void()> onTraits;

    protected:
    void traitCollectionDidChange(const TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        if (onTraits) {
            onTraits();
        }
    }
};

// The full stop of the chosen name goes after words: not after a number, a file, an address or a cut-off line.
bool takesStop(const std::string &name) {
    const auto from = name.find_last_of(' ');
    const std::string_view last = std::string_view(name).substr(from == std::string::npos ? 0 : from + 1);
    return !last.empty() && !std::ranges::all_of(last, [](unsigned char c) { return c < 0x80 && !std::isalpha(c); }) &&
           last.find_first_of("./\\:=") == std::string_view::npos && !last.ends_with("…");
}

// What a window's picture answers to besides a click: the pointer that comes to it and the menu.
class TileDelegate final : public PointerInteractionDelegate, public ContextMenuInteractionDelegate {
    public:
    std::function<void(PointD)> onPointer; // in the tile
    std::function<std::shared_ptr<Menu>()> menu;

    std::shared_ptr<PointerRegion> regionForRequest(
        PointerInteraction &, const PointerRegionRequest &request, const std::shared_ptr<PointerRegion> &region
    ) override {
        if (onPointer) {
            onPointer({request.location.x, request.location.y});
        }
        return region;
    }
    // Neither larger nor with a shadow: only its name and line say that it is the one
    std::optional<PointerStyle> styleForRegion(PointerInteraction &interaction, const std::shared_ptr<PointerRegion> &) override {
        auto still = PointerHoverEffect::effectWithPreview(TargetedPreview(interaction.view()));
        still->setPreferredTintMode(PointerEffectTintMode::None);
        still->setPrefersScaledContent(false);
        still->setPrefersShadow(false);
        return PointerStyle::styleWithEffect(still);
    }
    std::shared_ptr<ContextMenuConfiguration> configurationForMenuAtLocation(ContextMenuInteraction &, ipr::Point) override {
        return ContextMenuConfiguration::create("window", [menu = menu](const auto &) { return menu ? menu() : nullptr; });
    }
};

struct Tile {
    explicit Tile(std::string id) : address(std::move(id)) {
        picture->setUserInteractionEnabled(false);
        picture->setContentGravity(ipr::ContentGravity::Resize);
        picture->setClipsToBounds(true);
        ui::setRadius(*picture, kPicture);
        button->addSubview(picture);
        brim->setColor(tone(0x201b18, 0xfff9f1, .16f, .16f));
        brim->setUserInteractionEnabled(false);
        brim->setHidden(true);
        button->addSubview(brim);
        for (const auto &view : {emblem, icon}) {
            view->setUserInteractionEnabled(false);
            view->setContentGravity(ipr::ContentGravity::ResizeAspect);
            view->setTintColor(kInk);
            button->addSubview(view);
        }
        button->addSubview(letter);
        button->addSubview(title);
        button->addSubview(detail);
        edge->setColor(kSupport);
        line->setColor(kPoint);
        for (const std::shared_ptr<View> &view : {std::shared_ptr<View>(edge), std::shared_ptr<View>(line), stop}) {
            view->setUserInteractionEnabled(false);
            view->setHidden(true);
            button->addSubview(view);
        }
        const double pixel = 1 / ui::displayScale();
        stop->setBackgroundColor(kSupport);
        ui::setRadius(*stop, kDot / 2 + pixel, true);
        const auto dot = ui::plate(kDot / 2, kPoint, true);
        dot->setFrame({pixel, pixel, kDot, kDot});
        stop->addSubview(dot);
    }

    void show(const ShellContext &context, const HyprWindow &window, const os_services::HyprMonitor *monitor) {
        stableId = window.stableId;
        if (!pictured && window.width > 0 && window.height > 0) {
            ratio = double(window.height) / window.width;
        }
        name = !window.title.empty() ? window.title : !window.appClass.empty() ? window.appClass : "제목 없는 창";
        title->setText(name);
        space = workspaceBadge(window);
        state = stateBadge(window, monitor);
        if (std::exchange(appClass, window.appClass) != window.appClass || !named) {
            named = true;
            const auto app = ui::appPicture(context, appClass, 64);
            emblem->setImage(app);
            icon->setImage(app);
            letter->setText(app ? "" : monogram(appClass.empty() ? name : appClass));
        }
    }

    void setImage(std::shared_ptr<const Image> image) {
        if (!image || image == picture->image()) {
            return;
        }
        pictured = true;
        ratio = image->size().height / std::max(1., image->size().width);
        picture->setImage(std::move(image));
        layout(box);
    }

    // The picture as large as its place allows, on the left edge its name has too
    void layout(RectD frame) {
        box = frame;
        const double width = box.width, height = std::max(1., box.height - kCaption);
        const double wide = ui::snap(std::clamp(height / ratio, 1., width)), tall = ui::snap(std::min(height, wide * ratio));
        const RectD shown{0, height - tall, wide, tall};
        ui::place(*button, box);
        ui::place(*picture, shown);
        ui::place(*brim, shown);
        brim->setHidden(!pictured);
        const double reach = 4, pixel = 1 / ui::displayScale();
        ui::place(*line, {shown.x - reach, shown.y - reach, shown.width + 2 * reach, shown.height + 2 * reach});
        ui::place(*edge, {shown.x - reach - pixel, shown.y - reach - pixel, shown.width + 2 * (reach + pixel), shown.height + 2 * (reach + pixel)});
        const bool app = bool(icon->image());
        emblem->setHidden(pictured || !app);
        letter->setHidden(pictured || app);
        icon->setHidden(!app);
        ui::place(*emblem, {ui::snap((width - 64) / 2), ui::snap((height - 64) / 2), 64, 64});
        ui::place(*letter, {0, ui::snap((height - 32) / 2), width, 32});

        // Name and place on one line, 20 high in the 44 below the picture
        const double y = height + 12, from = app ? kIcon + 10 : 0;
        ui::place(*icon, {0, y + 1, kIcon, kIcon});
        std::string note = state.empty() ? space : space.empty() ? state : space + " · " + state;
        detail->setText(note);
        const double least = std::min(120., title->width()) + kDotRoom + 12;
        if (detail->width() > width - from - least && !state.empty()) {
            detail->setText(space);
        }
        if (detail->width() > width - from - least) {
            detail->setText("");
        }
        const double note_ = detail->width();
        ui::place(*detail, {width - note_, y, note_, 20});
        const double room = std::max(1., width - from - (note_ > 0 ? note_ + 12 : 0));
        const double text = title->width(), given = std::min(text, std::max(1., room - kDotRoom));
        const bool whole = text <= room - kDotRoom;
        ui::place(*title, {from, y, whole ? given : room, 20});
        stop->setHidden(!chosen || !whole || !takesStop(name));
        const double middle = y + title->baseline(20) - 2, size = kDot + 2 * pixel;
        ui::place(*stop, {ui::snap(from + text + 6 - size / 2), ui::snap(middle - size / 2), size, size});
    }

    void choose(bool now) {
        chosen = now;
        title->setWeight(now ? FontWeight::Semibold : FontWeight::Medium);
        line->setHidden(!now);
        edge->setHidden(!now);
        layout(box);
    }

    std::string address, stableId, appClass, name, space, state;
    double ratio = .625; // height by width
    RectD box;           // in the scrolling area
    bool pictured = false, named = false, chosen = false;
    std::shared_ptr<Button> button = std::make_shared<Button>();
    std::shared_ptr<ImageView> picture = std::make_shared<ImageView>(), emblem = std::make_shared<ImageView>(), icon = std::make_shared<ImageView>();
    std::shared_ptr<Words> title = Words::create(14, FontWeight::Medium, kInk), detail = Words::create(13, FontWeight::Medium, kSub, TextAlignment::Right);
    std::shared_ptr<Words> letter = Words::create(24, FontWeight::Semibold, kInk, TextAlignment::Center);
    std::shared_ptr<View> stop = std::make_shared<View>();
    // Tells a white window from light glass
    std::shared_ptr<ui::OutlineView> brim = std::make_shared<ui::OutlineView>(kPicture, 1 / ui::displayScale());
    std::shared_ptr<ui::OutlineView> edge = std::make_shared<ui::OutlineView>(kPicture + 4 + 1 / ui::displayScale(), 2 + 2 / ui::displayScale());
    std::shared_ptr<ui::OutlineView> line = std::make_shared<ui::OutlineView>(kPicture + 4, 2);
    std::shared_ptr<TileDelegate> delegate = std::make_shared<TileDelegate>();
    std::shared_ptr<ContextMenuInteraction> menu;
};

} // namespace

struct OverviewPanel::Impl {
    Impl(OverviewPanel &panel, ShellContext &context)
        : owner(panel), context(context), overlay(context, "os-overview"), later(context.app.loop()) {
        overlay.setTrimAfterEnter(true);
        overlay.setKeyHandler([this](const auto &event) { return handle(event); });
        overlay.onHidden = [this] {
            reset();
            notify(false);
        };
        const auto root = overlay.root();
        root->onBackgroundTap = [this](ui::Button, PointD at) {
            const bool inside = at.x >= card.x && at.x < card.right() && at.y >= card.y && at.y < card.bottom();
            if (!inside) {
                close();
            }
        };
        root->onLayout = [this] {
            const auto bounds = overlay.root()->bounds().size;
            const SizeD size{bounds.width, bounds.height};
            if (glass && size != outputSize && size.width > 0 && size.height > 0) {
                layout(size);
            }
        };
    }

    void notify(bool open) {
        if (std::exchange(announced, open) != open && owner.onOpenChanged) {
            owner.onOpenChanged(open);
        }
    }

    void build() {
        glass = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(GlassEffectStyle::Regular));
        glass->setContinuousCornerRadius(kCardRadius);
        overlay.root()->addSubview(glass);
        overlay.setGlassProfile(glass, wayland::GlassProfile::Regular);
        sheet = std::make_shared<Sheet>();
        sheet->onTraits = [this] { inkSegments(); };
        glass->contentView()->addSubview(sheet);

        scroll = std::make_shared<ScrollView>();
        scroll->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
        scroll->setBounces(false);
        scroll->setDelaysContentTouches(false);
        scroll->setShowsHorizontalScrollIndicator(false);
        scroll->topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
        sheet->addSubview(scroll);

        heading = Words::create(24, FontWeight::Semibold, kInk);
        heading->setText("열린 창");
        sheet->addSubview(heading);
        count = Words::create(15, FontWeight::Medium, kSub);
        sheet->addSubview(count);
        scope = std::make_shared<SegmentedControl>();
        scope->setSegments({Segment{"전체", {}}, Segment{"현재", {}}});
        scope->setPointerInteractionEnabled(true);
        scope->setAction([this](auto) { changeScope(scope->selectedSegmentIndex() == 0); });
        sheet->addSubview(scope);
        inkSegments();

        empty = Words::create(16, FontWeight::Semibold, kInk, TextAlignment::Center);
        sheet->addSubview(empty);
    }

    void inkSegments() {
        if (scope) {
            const auto &traits = sheet->traitCollection();
            scope->setImage(segmentPicture("전체", traits), 0);
            scope->setImage(segmentPicture("현재", traits), 1);
        }
    }

    void open(bool allWorkspaces) {
        if (overlay.isOpen()) {
            if (all == allWorkspaces) {
                close();
            } else {
                changeScope(allWorkspaces);
            }
            return;
        }
        reset();
        all = allWorkspaces;
        const auto output = ui::outputInfo(context.app, ui::focusedOutput(context));
        scale = std::max(1., output.scale);
        outputSize = ui::sizeOf(output);
        build();
        scope->setSelectedSegmentIndex(all ? 0 : 1);
        if (auto *hypr = context.services.hypr) {
            if (const auto *active = hypr->activeWindow()) {
                selected = active->address;
            }
            listeners.add(hypr->changed, [this] { refresh(); });
            hypr->update();
        }
        refresh();
        // The glass comes up in its place; only what lies in it has a way to go
        overlay.root()->setAlpha(0);
        sheet->setTransform(ipr::Transform3D::translation(0, 8));
        overlay.open(output.name, .2, [this] {
            overlay.root()->setAlpha(1);
            sheet->setTransform({});
        });
        notify(true);
    }

    void reset() {
        listeners.clear();
        ++generation;
        if (glass) {
            glass->removeFromSuperview();
        }
        tiles.clear();
        captures.clear();
        selected.clear();
        pointer.reset();
        glass.reset();
        sheet.reset();
        scroll.reset();
        scope.reset();
        heading.reset();
        count.reset();
        empty.reset();
    }

    void close(std::function<void()> after = {}) {
        if (!overlay.isOpen()) {
            return;
        }
        listeners.clear();
        overlay.close(.14, [this] { overlay.root()->setAlpha(0); }, std::move(after));
        notify(false);
    }

    void changeScope(bool showAll) {
        if (all == showAll || !overlay.isOpen()) {
            return;
        }
        all = showAll;
        const size_t index = all ? 0 : 1;
        if (scope->selectedSegmentIndex() != index) {
            scope->setSelectedSegmentIndex(index, true);
        }
        scroll->setContentOffset({});
        refresh();
        reveal(false);
    }

    // A window keeps its tile for as long as it is shown: a menu that is open on it stays, and so does its picture.
    void refresh() {
        const auto *hypr = context.services.hypr;
        const int current = hypr ? hypr->focusedWorkspace() : 1;
        const auto windows = hypr ? overviewWindows(hypr->windows(), all, current) : std::vector<const HyprWindow *>{};
        const int old = selection();
        const size_t before = tiles.size();
        std::vector<Tile> next;
        for (const auto *window : windows) {
            const auto kept = std::ranges::find(tiles, window->address, &Tile::address);
            next.push_back(kept != tiles.end() ? std::move(*kept) : make(window->address));
            if (kept != tiles.end()) {
                kept->address.clear();
            }
            const auto &monitors = hypr->monitors();
            const auto monitor = std::ranges::find(monitors, window->monitor, &os_services::HyprMonitor::id);
            next.back().show(context, *window, monitor == monitors.end() ? nullptr : &*monitor);
        }
        for (const auto &gone : tiles) {
            if (gone.button && !gone.address.empty()) {
                gone.button->removeFromSuperview();
            }
        }
        tiles = std::move(next);
        const auto wanted = selected;
        if (tiles.empty()) {
            selected.clear();
        } else if (selection() < 0) {
            const auto *active = hypr->activeWindow();
            selected = active && old < 0 ? active->address : "";
            if (selection() < 0) {
                selected = tiles[size_t(std::clamp(old, 0, int(tiles.size()) - 1))].address;
            }
        }
        count->setText(std::to_string(tiles.size()) + "개");
        count->setHidden(tiles.empty());
        empty->setHidden(!tiles.empty());
        empty->setText(all ? "열린 창이 없어요." : "이 작업 공간에는 열린 창이 없어요.");
        for (auto &tile : tiles) {
            tile.chosen = tile.address == selected;
        }
        layout(outputSize);
        if (selected != wanted || tiles.size() != before) {
            reveal(false);
        }
        for (auto &tile : tiles) {
            snapshot(tile);
        }
    }

    Tile make(const std::string &address) {
        Tile tile(address);
        tile.button->setAction([this, address](auto) { pick(address); });
        tile.delegate->onPointer = [this, address, view = std::weak_ptr<View>(tile.button)](PointD at) {
            const auto button = view.lock();
            const auto point = button ? button->convertPointToView({at.x, at.y}, overlay.root()) : std::nullopt;
            if (point) {
                hover(address, {std::round(point->x), std::round(point->y)});
            }
        };
        tile.delegate->menu = [this, address] { return menuOf(address); };
        tile.button->addInteraction(std::make_shared<PointerInteraction>(tile.delegate));
        tile.menu = std::make_shared<ContextMenuInteraction>(tile.delegate);
        tile.button->addInteraction(tile.menu);
        scroll->addSubview(tile.button);
        return tile;
    }

    // A single image per stable Wayland toplevel, shared between scopes and discarded on hide.
    // A capture may finish after a close, or even after the next invocation of the overview.
    void snapshot(Tile &tile) {
        if (!context.services.screencopy || tile.stableId.empty()) {
            return;
        }
        const auto [it, inserted] = captures.try_emplace(tile.stableId);
        if (!inserted) {
            tile.setImage(it->second);
            return;
        }
        const auto reply = later.guard([this, id = tile.stableId, run = generation](const os_services::ImagePtr &pixels, const std::string &) {
            if (generation != run || !overlay.isOpen() || !pixels) {
                return;
            }
            auto image = ui::toImage(pixels, scale);
            captures[id] = image;
            if (auto found = std::ranges::find(tiles, id, &Tile::stableId); found != tiles.end()) {
                found->setImage(std::move(image));
            }
        });
        context.services.screencopy->capture(os_services::CaptureTarget::ofWindow(tile.stableId), reply,
            int(std::ceil(kPreviewMaxWidth * scale)), int(std::ceil(kPreviewMaxHeight * scale)));
    }

    void layout(SizeD size) {
        outputSize = size;
        const auto prefs = context.services.system ? context.services.system->barPrefs() : os_services::BarPrefs{};
        const auto taken = barGeometry(parseEdge(prefs.edge), prefs.autoHide, size).reserved;
        const double freeWidth = size.width - taken.left - taken.right, freeHeight = size.height - taken.top - taken.bottom;
        const double width = std::max(1., std::min(kCardWidth, freeWidth - kAround)), height = std::max(1., std::min(kCardHeight, freeHeight - kAround));
        const auto span = [](double from, double length) { return std::pair{ui::snap(from), ui::snap(from + length) - ui::snap(from)}; };
        const auto [x, w] = span(taken.left + (freeWidth - width) / 2, width);
        const auto [y, h] = span(taken.top + (freeHeight - height) / 2, height);
        card = {x, y, w, h};
        ui::place(*glass, card);
        ui::place(*sheet, {0, 0, w, h});

        ui::place(*heading, {kPad, kPad + 8, heading->width(), 32});
        const double line = kPad + 8 + heading->baseline(32);
        ui::place(*count, {kPad + heading->width() + 12, ui::snap(line - count->baseline(22)), count->width(), 22});
        constexpr double segments = 144;
        ui::place(*scope, {w - kPad - segments, kPad + 8, segments, 32});

        const double top = kPad + kHeader + kBelowHeader;
        const SizeD room{std::max(1., w - 2 * kPad), std::max(1., h - top - kPad)};
        // Places have the shape of a window that fills the screen, so none moves when a picture comes in
        fit = fitGrid(tiles.size(), room, std::clamp(freeHeight / std::max(1., freeWidth), .5, .75), kCaption, kGutter);
        // As far as the sheet reaches below, where a longer list goes on
        view = {kPad - kReach, top - kReach, room.width + 2 * kReach, room.height + kReach + (fit.scrolls ? kPad : kReach)};
        scroll->setFrame(ui::rect(view));
        for (size_t i = 0; i < tiles.size(); ++i) {
            auto box = gridTile(fit, i, tiles.size(), room, kGutter);
            box.x += kReach;
            box.y += kReach;
            tiles[i].box = box;
            tiles[i].choose(tiles[i].chosen);
        }
        scroll->setContentSize({view.width, fit.scrolls ? kReach + fit.height + kPad : view.height});
        scroll->setScrollEnabled(fit.scrolls);
        scroll->setShowsVerticalScrollIndicator(fit.scrolls);
        // Nothing passes below the header, so there is nothing to soften there
        scroll->topEdgeEffect().setHidden(!fit.scrolls);
        ui::place(*empty, {kPad, ui::snap(top + (room.height - kPad) / 2 - 12), room.width, 24});
    }

    int selection() const {
        const auto found = std::ranges::find(tiles, selected, &Tile::address);
        return found == tiles.end() ? -1 : int(found - tiles.begin());
    }

    RectD frame(const Tile &tile) const {
        return {card.x + view.x + tile.box.x, card.y + view.y + tile.box.y - scroll->contentOffset().y, tile.box.width, tile.box.height};
    }

    void reveal(bool animated) {
        const int current = selection();
        if (current >= 0 && fit.scrolls) {
            const auto &box = tiles[size_t(current)].box;
            scroll->scrollRectToVisible({box.x, box.y - kReach, box.width, box.height + 2 * kReach}, animated);
        }
    }

    void select(int index) {
        const int old = selection();
        if (index < 0 || index >= int(tiles.size()) || index == old) {
            return;
        }
        selected = tiles[size_t(index)].address;
        View::performWithoutAnimation([&] {
            if (old >= 0) {
                tiles[size_t(old)].choose(false);
            }
            tiles[size_t(index)].choose(true);
        });
    }

    void step(int index) {
        select(index);
        reveal(true);
    }

    // A picture that comes to rest below a still pointer is not one the hand went to
    void hover(const std::string &address, PointD at) {
        if (!overlay.isOpen() || !pointer || *pointer == at) {
            pointer = at;
            return;
        }
        pointer = at;
        if (const auto found = std::ranges::find(tiles, address, &Tile::address); found != tiles.end()) {
            select(int(found - tiles.begin()));
        }
    }

    std::shared_ptr<Menu> menuOf(const std::string &address) {
        const auto *window = context.services.hypr ? context.services.hypr->window(address) : nullptr;
        const auto found = std::ranges::find(tiles, address, &Tile::address);
        if (!window || found == tiles.end()) {
            return nullptr;
        }
        select(int(found - tiles.begin()));
        std::vector<std::shared_ptr<MenuElement>> spaces;
        for (int id = 1; id <= kUserWorkspaces; ++id) {
            auto move = Action::create("공간 " + std::to_string(id) + "로 이동", [this, address, id](Action &) {
                if (context.services.hypr) {
                    context.services.hypr->moveWindowToWorkspace(address, id);
                }
            });
            if (window->workspaceId == id) {
                move->setTitle("지금 공간 " + std::to_string(id));
                move->setAttributes(MenuElementAttributes::Disabled);
            }
            spaces.push_back(std::move(move));
        }
        auto shut = Action::create("창 닫기", ui::symbol("xmark", 16), {}, [this, address](Action &) { remove(address); });
        shut->setAttributes(MenuElementAttributes::Destructive);
        // A name that was cut off can be read here
        return Menu::create(found->name, {Menu::create({}, nullptr, {}, MenuOptions::DisplayInline, std::move(spaces)), shut});
    }

    bool dismissMenu() {
        for (const auto &tile : tiles) {
            if (tile.menu->presentedMenuView()) {
                tile.menu->dismissMenu();
                return true;
            }
        }
        return false;
    }

    void pick(std::string address) {
        if (!address.empty()) {
            close([hypr = context.services.hypr, address = std::move(address)] {
                if (hypr) {
                    hypr->focusWindow(address);
                }
            });
        }
    }

    void remove(const std::string &address) {
        if (auto *hypr = context.services.hypr; overlay.isOpen() && hypr && !address.empty()) {
            hypr->closeWindow(address);
        }
    }

    void switchWorkspace(int id) {
        close([hypr = context.services.hypr, id] {
            if (hypr) {
                hypr->focusWorkspace(id);
            }
        });
    }

    bool handle(const wayland::KeyInput &event) {
        if (!overlay.isOpen() || !event.pressed) {
            return false;
        }
        const auto key = event.keycode;
        if (dismissMenu() && key == KEY_ESC) {
            return true;
        }
        const int current = selection();
        if (key >= KEY_1 && key < KEY_1 + kUserWorkspaces) {
            const int next = int(key - KEY_1) + 1;
            if (event.modifiers & wayland::ModifierShift) {
                if (context.services.hypr && current >= 0) {
                    context.services.hypr->moveWindowToWorkspace(selected, next);
                }
            } else {
                switchWorkspace(next);
            }
            return true;
        }
        switch (key) {
            case KEY_ESC: close(); break;
            case KEY_TAB: if (!event.repeats) changeScope(!all); break;
            case KEY_DELETE: if (!event.repeats) remove(selected); break;
            case KEY_KPENTER:
            case KEY_ENTER: pick(selected); break;
            case KEY_LEFT: step(current - 1); break;
            case KEY_RIGHT: step(current + 1); break;
            case KEY_UP: step(current - fit.columns); break;
            case KEY_DOWN:
                if (current >= 0 && current / fit.columns + 1 < fit.rows) {
                    step(std::min(current + fit.columns, int(tiles.size()) - 1));
                }
                break;
            case KEY_HOME: step(0); break;
            case KEY_END: step(int(tiles.size()) - 1); break;
            case KEY_PAGEUP:
            case KEY_PAGEDOWN: {
                const int rows = std::max(1, int((view.height + kGutter) / (fit.tileHeight + kGutter)));
                step(std::max(0, std::min(current + (key == KEY_PAGEUP ? -rows : rows) * fit.columns, int(tiles.size()) - 1)));
                break;
            }
        }
        return true;
    }

    OverviewPanel &owner;
    ShellContext &context;
    ui::Overlay overlay;
    ui::Later later;
    ui::Connections listeners;
    bool announced = false, all = true;
    unsigned generation = 0;
    double scale = 1;
    SizeD outputSize;
    GridFit fit;
    RectD card, view; // on the output, and the scrolling area in the card
    std::optional<PointD> pointer;
    std::string selected;
    std::vector<Tile> tiles;
    std::map<std::string, std::shared_ptr<const Image>> captures;
    std::shared_ptr<VisualEffectView> glass;
    std::shared_ptr<Sheet> sheet;
    std::shared_ptr<Words> heading, count, empty;
    std::shared_ptr<SegmentedControl> scope;
    std::shared_ptr<ScrollView> scroll;
};

OverviewPanel::OverviewPanel(ShellContext &context) : impl_(std::make_unique<Impl>(*this, context)) {}
OverviewPanel::~OverviewPanel() { shutdown(); }
void OverviewPanel::open(bool allWorkspaces) { impl_->open(allWorkspaces); }
void OverviewPanel::close() { impl_->close(); }
bool OverviewPanel::isOpen() const { return impl_->overlay.isOpen(); }
void OverviewPanel::setAppearance(bool lightMode) {
    impl_->overlay.setAppearance(lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}
void OverviewPanel::setVisible(bool visible) {
    if (!visible) {
        close();
    } else if (!isOpen()) {
        open(true);
    }
}
void OverviewPanel::shutdown() { impl_->overlay.closeNow(); }
std::optional<RectD> OverviewPanel::cardFrame(const std::string &address) const {
    const auto found = std::ranges::find(impl_->tiles, address, &Tile::address);
    if (!isOpen() || found == impl_->tiles.end()) {
        return {};
    }
    return impl_->frame(*found);
}
std::string OverviewPanel::selectedWindow() const { return isOpen() ? impl_->selected : std::string{}; }
size_t OverviewPanel::cardCount() const { return isOpen() ? impl_->tiles.size() : 0; }
uiui::LinuxHost &OverviewPanel::host() const { return impl_->overlay.host(); }

} // namespace os_shell::bar
