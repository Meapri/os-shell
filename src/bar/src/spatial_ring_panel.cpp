// Eight lenses around the hand and one that lets go. The desktop shows between them.
#include "os_shell/bar/spatial_ring_panel.hpp"

#include "ui.hpp"

#include "Scene/ImageContent.h"
#include "UiUi/Animation/SpringState.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/LiquidLens/LiquidLensView.h"
#include "UiUi/VisualEffects/GlassEffect.h"

#include <linux/input-event-codes.h>

#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace os_shell::bar {
namespace {

using namespace uiui;

constexpr double kPetal = 64, kHub = 2 * kRingHub, kDiameter = 2 * kRingRadius;
constexpr double kStep = 2 * std::numbers::pi / kRingSectors;
const ipr::Rect kDisc{0, 0, kDiameter, kDiameter};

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
const auto kDanger = tone(0x942e39, 0xffbdbb);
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
    void setLines(size_t lines) { label_->setNumberOfLines(lines); }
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

// A symbol with its support below it
class Glyph final : public View {
    public:
    static std::shared_ptr<Glyph> create(const std::string &name, double points) {
        auto view = std::make_shared<Glyph>();
        view->setUserInteractionEnabled(false);
        const auto image = ui::symbol(name, points);
        view->support_->setTintColor(kSupport);
        view->support_->setImage(image ? haloOf(image->source(), image->scale()) : nullptr);
        view->image_->setImage(image);
        for (const auto &part : {view->support_, view->image_}) {
            part->setContentGravity(ipr::ContentGravity::Center);
            view->addSubview(part);
        }
        return view;
    }
    void setColor(const Color &color) { image_->setTintColor(color); }

    protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        for (const auto &part : {support_, image_}) {
            if (const auto &image = part->image()) {
                const auto size = image->size();
                ui::place(*part, {ui::snap((bounds().size.width - size.width) / 2), ui::snap((bounds().size.height - size.height) / 2), size.width, size.height});
            }
        }
    }

    private:
    std::shared_ptr<ImageView> support_ = std::make_shared<ImageView>(), image_ = std::make_shared<ImageView>();
};

ipr::Point bearing(double sector, double radius) {
    return {kRingRadius + radius * std::sin(sector * kStep), kRingRadius - radius * std::cos(sector * kStep)};
}

struct Command {
    const char *symbol;
    const char *word; // in the circle
    const char *line; // in the middle, over two lines at most
};

Command command(RingAction action, const os_services::HyprWindow *window) {
    switch (action) {
        case RingAction::Maximize:
            return window && (window->maximized || window->fullscreen) ? Command{"rectangle.on.rectangle", "복원", "원래\n크기로"}
                                                                       : Command{"arrow.up.left.and.arrow.down.right", "최대화", "화면\n가득히"};
        case RingAction::ToggleFloating:
            return window && window->floating ? Command{"rectangle.split.3x1", "타일로", "타일로\n맞추기"} : Command{"square.on.square", "띄우기", "창을\n띄우기"};
        case RingAction::SnapRight: return {"sidebar.right", "오른쪽", "오른쪽에\n배치"};
        case RingAction::Park: return {"arrow.down.circle", "보관", "버블로\n보관"};
        case RingAction::AskAgent: return {"message", "질문", "에이전트\n에게 질문"};
        case RingAction::Close: return {"xmark", "닫기", "창 닫기"};
        case RingAction::SnapLeft: return {"sidebar.left", "왼쪽", "왼쪽에\n배치"};
        case RingAction::Cancel: return {"arrow.counterclockwise", "취소", "취소"};
    }
    return {};
}

// It is there from the press to the end of its way back, and asks for no frame before or after.
class PressLens final : public LiquidLensView {
    public:
    PressLens() : LiquidLensView(LiquidLensStyle::Small) {
        setUserInteractionEnabled(false);
        setRestingBackgroundColor(Color::clear());
        setHidden(true);
    }
    void press() {
        setHidden(false);
        setLifted(true);
    }
    void release() {
        if (!isHidden()) {
            setLifted(false);
            setNeedsAnimationUpdate();
        }
    }
    void drop() {
        forceUnliftWithoutAnimations();
        setHidden(true);
    }

    protected:
    bool advanceAnimations(double timestamp) override {
        const bool pending = LiquidLensView::advanceAnimations(timestamp);
        if (!pending && !isLifted()) {
            setHidden(true);
        }
        return pending;
    }
};

// One circle of glass and what lies in it: the lens at the bottom, the letters in front of it and still.
struct Petal {
    static std::shared_ptr<VisualEffectView> glass(double diameter) {
        auto view = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(GlassEffectStyle::Clear));
        view->setCornerRadius(diameter / 2, false);
        view->setUserInteractionEnabled(false);
        return view;
    }
    std::shared_ptr<VisualEffectView> card = glass(kPetal);
    std::shared_ptr<View> well = std::make_shared<View>();
    std::shared_ptr<Glyph> glyph;
    std::shared_ptr<Words> word;
    RectD frame;
    bool available = true;
};

// The whole sector takes the click, out to the rim of the ring and between the circles.
class SectorButton final : public Button {
    public:
    explicit SectorButton(int sector) : sector_(sector) {}
    bool pointInside(ipr::Point point) const override {
        const auto middle = center();
        const auto size = bounds().size;
        return ringSector(point.x + middle.x - size.width / 2 - kRingRadius, point.y + middle.y - size.height / 2 - kRingRadius) == sector_;
    }

    private:
    int sector_;
};

class HubButton final : public Button {
    public:
    bool pointInside(ipr::Point point) const override { return std::hypot(point.x - kRingHub, point.y - kRingHub) < kRingHub; }
};

class Ring final : public View {
    public:
    enum class By { Pointer, Keys };

    void build(ui::Overlay &overlay, const os_services::HyprWindow *window, const std::function<void(int)> &pick) {
        setFrame(kDisc);
        for (int i = 0; i < kRingSectors; ++i) {
            auto &petal = petals_[size_t(i)];
            const auto action = ringAction(i);
            const auto what = command(action, window);
            petal.frame = {ui::snap(bearing(i, kRingItemRadius).x - kPetal / 2), ui::snap(bearing(i, kRingItemRadius).y - kPetal / 2), kPetal, kPetal};
            petal.available = window || !ringActionNeedsWindow(action);
            ui::place(*petal.card, petal.frame);
            addSubview(petal.card);
            overlay.setGlassProfile(petal.card, wayland::GlassProfile::Clear);
            const auto &content = petal.card->contentView();
            petal.well->setFrame({0, 0, kPetal, kPetal});
            petal.well->setUserInteractionEnabled(false);
            content->addSubview(petal.well);
            petal.glyph = Glyph::create(what.symbol, 20);
            petal.glyph->setFrame({20, 10, 24, 24});
            content->addSubview(petal.glyph);
            petal.word = Words::create(13, FontWeight::Medium, kInk, TextAlignment::Center);
            petal.word->setText(what.word);
            petal.word->setFrame({4, 34, kPetal - 8, 18});
            content->addSubview(petal.word);
            lines_[size_t(i)] = petal.available ? what.line : "열린 창이\n없어요";
            dress(i);
        }
        hub_ = Petal::glass(kHub);
        ui::place(*hub_, {kRingRadius - kRingHub, kRingRadius - kRingHub, kHub, kHub});
        addSubview(hub_);
        overlay.setGlassProfile(hub_, wayland::GlassProfile::Clear);
        line_ = Words::create(14, FontWeight::Semibold, kInk, TextAlignment::Center);
        line_->setLines(2);
        line_->setText("취소");
        line_->setFrame({6, 18, kHub - 12, 44});
        hub_->contentView()->addSubview(line_);

        // Around the circle the keys are on. After all glass: what is drawn below a card keeps the compositor from it.
        constexpr double reach = kPetal / 2 + 4;
        const double pixel = 1 / ui::displayScale();
        focus_->setUserInteractionEnabled(false);
        focus_->setHidden(true);
        focus_->setFrame({0, 0, 2 * (reach + pixel), 2 * (reach + pixel)});
        const auto edge = std::make_shared<ui::OutlineView>(reach + pixel, 2 + 2 * pixel);
        edge->setColor(kSupport);
        edge->setFrame({0, 0, 2 * (reach + pixel), 2 * (reach + pixel)});
        const auto line = std::make_shared<ui::OutlineView>(reach, 2);
        line->setColor(kPoint);
        line->setFrame({pixel, pixel, 2 * reach, 2 * reach});
        focus_->addSubview(edge);
        focus_->addSubview(line);
        addSubview(focus_);

        for (int i = 0; i < kRingSectors; ++i) {
            auto button = std::make_shared<SectorButton>(i);
            ui::place(*button, petals_[size_t(i)].frame);
            button->setEnabled(petals_[size_t(i)].available);
            button->setAction([pick, i](auto) { pick(i); });
            button->addAction([this, i](auto) { press(i); }, ControlEvent::TouchDown | ControlEvent::TouchDragEnter);
            button->addAction([this](auto) { lens_->release(); },
                              ControlEvent::TouchUpInside | ControlEvent::TouchUpOutside | ControlEvent::TouchCancel | ControlEvent::TouchDragExit);
            addSubview(button);
        }
        auto cancel = std::make_shared<HubButton>();
        cancel->setFrame({kRingRadius - kRingHub, kRingRadius - kRingHub, kHub, kHub});
        cancel->setAction([pick](auto) { pick(-1); });
        addSubview(cancel);
    }

    bool pointInside(ipr::Point at) const override { return std::hypot(at.x - kRingRadius, at.y - kRingRadius) <= kRingRadius; }

    // What it says and what it would do change at once. Only the line around the keys' circle has a way to go.
    void select(int sector, By by) {
        const bool keys = by == By::Keys && sector >= 0;
        if (sector == selected_ && keys == !focus_->isHidden()) {
            return;
        }
        const int before = std::exchange(selected_, sector);
        for (const int changed : {before, sector}) {
            if (changed >= 0) {
                dress(changed);
            }
        }
        line_->setText(sector < 0 ? "취소" : lines_[size_t(sector)]);
        if (!keys) {
            focus_->setHidden(true);
            angle_.snap(std::max(sector, 0));
            clock_.reset();
            return;
        }
        if (focus_->isHidden()) {
            focus_->setHidden(false);
            angle_.snap(before >= 0 ? before : sector);
        }
        // From 8 to 1 it is one step past the top, not seven back
        angle_.setTarget(angle_.value() + std::remainder(sector - angle_.value(), double(kRingSectors)));
        circle();
        setNeedsAnimationUpdate();
    }

    int selection() const { return selected_; }
    // An animation of a lens that is taken away with its window would never end
    void release() { lens_->drop(); }

    protected:
    bool advanceAnimations(double timestamp) override {
        if (!angle_.isRunning()) {
            clock_.reset();
            return false;
        }
        const bool moving = angle_.advance(timestamp - clock_.value_or(timestamp), SpringTolerance{.0005, .005});
        clock_ = moving ? std::optional(timestamp) : std::nullopt;
        circle();
        return moving;
    }

    private:
    void dress(int sector) {
        const auto &petal = petals_[size_t(sector)];
        const bool lit = sector == selected_ && petal.available;
        petal.glyph->setColor(!petal.available ? kSub : !lit ? kInk : ringAction(sector) == RingAction::Close ? kDanger : kPoint);
        petal.word->setColor(petal.available ? kInk : kSub);
        petal.word->setWeight(lit ? FontWeight::Semibold : petal.available ? FontWeight::Medium : FontWeight::Regular);
    }

    void press(int sector) {
        const auto &petal = petals_[size_t(sector)];
        if (lens_->superview() != petal.well) {
            lens_->drop();
            lens_->removeFromSuperview();
            petal.well->addSubview(lens_);
            lens_->setFrame({0, 0, kPetal, kPetal});
            lens_->setLiftedContainerView(petal.well);
            lens_->setLensGeometry({kPetal / 2, kPetal / 2}, {44, 36}, {52, 44});
        }
        lens_->press();
    }

    void circle() { focus_->setCenter(bearing(angle_.value(), kRingItemRadius)); }

    std::array<Petal, kRingSectors> petals_;
    std::array<std::string, kRingSectors> lines_;
    std::shared_ptr<VisualEffectView> hub_;
    std::shared_ptr<Words> line_;
    std::shared_ptr<View> focus_ = std::make_shared<View>();
    std::shared_ptr<PressLens> lens_ = std::make_shared<PressLens>();
    SpringState angle_{0, Spring::fromSettlingDuration(.16, 1)};
    std::optional<double> clock_;
    int selected_ = -1;
};

} // namespace

struct SpatialRingPanel::Impl {
    Impl(SpatialRingPanel &panel, ShellContext &context) : owner(panel), context(context), overlay(context, "os-spatial-ring") {
        overlay.setKeyHandler([this](const auto &key) { return handle(key); });
        const auto root = overlay.root();
        root->onPointerMove = [this](PointD point) {
            // It opens around the pointer, which rests in the middle until the hand moves
            if (overlay.isOpen() && std::exchange(pointer, point) != point) {
                ring->select(ringSector(point.x - origin.x, point.y - origin.y), Ring::By::Pointer);
            }
        };
        root->onPointerInside = [this](bool inside) {
            if (!inside && ring) {
                ring->select(-1, Ring::By::Pointer);
            }
        };
        root->onBackgroundTap = [this](ui::Button, PointD) { close(); };
        root->onLayout = [this] {
            const auto size = overlay.root()->bounds().size;
            if (ring && size.width > 0 && size.height > 0) {
                place({size.width, size.height});
            }
        };
        overlay.onHidden = [this] {
            clear();
            notify(false);
        };
    }

    void clear() {
        listeners.clear();
        if (ring) {
            ring->release();
            ring->removeFromSuperview();
            ring.reset();
        }
    }

    void notify(bool open) {
        if (std::exchange(announced, open) != open && owner.onOpenChanged) {
            owner.onOpenChanged(open);
        }
    }

    void place(SizeD size) {
        origin = ringCenter(at, size);
        ui::place(*ring, {origin.x - kRingRadius, origin.y - kRingRadius, kDiameter, kDiameter});
    }

    void open(const uiui::wayland::OutputInfo &output, std::optional<PointD> point) {
        if (overlay.isOpen()) {
            close();
            return;
        }
        clear();
        at = point;
        pointer = point.value_or(PointD{-1, -1});
        auto *hypr = context.services.hypr;
        const auto *window = hypr ? hypr->activeWindow() : nullptr;
        address = window ? window->address : "";
        ring = std::make_shared<Ring>();
        ring->build(overlay, window, [this](int sector) { activate(sector); });
        place(ui::sizeOf(output));
        overlay.root()->addSubview(ring);
        if (hypr && window) {
            // Without its window there is nothing left to choose
            listeners.add(hypr->changed, [this, hypr] {
                if (!hypr->window(address)) {
                    close();
                }
            });
        }
        overlay.root()->setAlpha(0);
        overlay.open(output.name, .16, [this] { overlay.root()->setAlpha(1); });
        notify(true);
    }

    bool allowed(int sector) const { return !address.empty() || !ringActionNeedsWindow(ringAction(sector)); }

    void activate(int sector) {
        if (!overlay.isOpen() || !allowed(sector)) {
            return;
        }
        const auto action = ringAction(sector);
        if (action == RingAction::Cancel) {
            close();
            return;
        }
        // Nothing about focus after unmapping should change the target of this command.
        close([this, action, target = address] {
            if (action == RingAction::AskAgent) {
                if (context.actions.openQuickAgent) {
                    context.actions.openQuickAgent({});
                }
                return;
            }
            auto *hypr = context.services.hypr;
            const auto *window = hypr ? hypr->window(target) : nullptr;
            if (!window) {
                return;
            }
            using os_services::SnapZone;
            switch (action) {
                case RingAction::Maximize:
                    hypr->snapWindow(window->maximized || window->fullscreen ? SnapZone::Restore : SnapZone::Maximize, target);
                    break;
                case RingAction::SnapLeft: hypr->snapWindow(SnapZone::Left, target); break;
                case RingAction::SnapRight: hypr->snapWindow(SnapZone::Right, target); break;
                case RingAction::Park: hypr->parkToBubble(target); break;
                case RingAction::ToggleFloating: hypr->toggleFloating(target); break;
                case RingAction::Close: hypr->closeWindow(target); break;
                case RingAction::AskAgent:
                case RingAction::Cancel: break;
            }
        });
    }

    bool handle(const uiui::wayland::KeyInput &key) {
        if (!overlay.isOpen() || !key.pressed) {
            return false;
        }
        const auto turn = [&](Arrow direction) {
            const int sector = turnRing(ring->selection(), direction);
            if (allowed(sector)) {
                ring->select(sector, Ring::By::Keys);
            }
        };
        switch (key.keycode) {
            case KEY_ESC: close(); break;
            case KEY_UP: turn(Arrow::Up); break;
            case KEY_RIGHT: turn(Arrow::Right); break;
            case KEY_DOWN: turn(Arrow::Down); break;
            case KEY_LEFT: turn(Arrow::Left); break;
            case KEY_KPENTER:
            case KEY_ENTER: activate(ring->selection()); break;
            default:
                if (key.keycode >= KEY_1 && key.keycode <= KEY_8) {
                    activate(int(key.keycode - KEY_1));
                }
                break;
        }
        return true;
    }

    void close(std::function<void()> after = {}) {
        if (!overlay.isOpen()) {
            return;
        }
        listeners.clear();
        ring->release();
        overlay.close(.11, [this] { overlay.root()->setAlpha(0); }, std::move(after));
        notify(false);
    }

    SpatialRingPanel &owner;
    ShellContext &context;
    ui::Overlay overlay;
    ui::Connections listeners;
    std::shared_ptr<Ring> ring;
    PointD origin, pointer;
    std::optional<PointD> at;
    std::string address;
    bool announced = false;
};

SpatialRingPanel::SpatialRingPanel(ShellContext &context) : impl_(std::make_unique<Impl>(*this, context)) {}
SpatialRingPanel::~SpatialRingPanel() { shutdown(); }

void SpatialRingPanel::openAt(int x, int y) {
    if (isOpen()) {
        close();
        return;
    }
    for (const auto &output : impl_->context.app.outputs()) {
        const PointD at{x - output.position.x, y - output.position.y};
        if (at.x >= 0 && at.x < output.size.width && at.y >= 0 && at.y < output.size.height) {
            impl_->open(output, at);
            return;
        }
    }
    impl_->open(ui::outputInfo(impl_->context.app, {}), {});
}

void SpatialRingPanel::close() { impl_->close(); }
bool SpatialRingPanel::isOpen() const { return impl_->overlay.isOpen(); }
void SpatialRingPanel::setAppearance(bool lightMode) {
    impl_->overlay.setAppearance(lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}
void SpatialRingPanel::setVisible(bool visible) {
    if (!visible) {
        close();
    } else if (!isOpen()) {
        impl_->open(ui::outputInfo(impl_->context.app, ui::focusedOutput(impl_->context)), {});
    }
}
void SpatialRingPanel::shutdown() { impl_->overlay.closeNow(); }
PointD SpatialRingPanel::center() const { return impl_->origin; }
uiui::LinuxHost &SpatialRingPanel::host() const { return impl_->overlay.host(); }

} // namespace os_shell::bar
