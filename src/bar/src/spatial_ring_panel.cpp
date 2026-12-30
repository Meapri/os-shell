#include "os_shell/bar/spatial_ring_panel.hpp"

#include "ui.hpp"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <array>
#include <cmath>
#include <numbers>

namespace os_shell::bar {

using namespace uiui;
using os_services::SnapZone;
namespace color = ui::color;

namespace {
constexpr double kEnter = 0.18, kLeave = 0.085;
constexpr double kSize = 2 * kRingRadius;
constexpr double kDigitRadius = 141;

struct Item {
    RingAction action;
    const char *symbol;
    const char *label;
};
// In the order of their digits
constexpr std::array<Item, kRingSectors> kItems{{
    {RingAction::SnapLeft, "sidebar.left", "좌반분할"},
    {RingAction::SnapRight, "sidebar.right", "우반분할"},
    {RingAction::Maximize, "arrow.up.left.and.arrow.down.right", "최대화"},
    {RingAction::ToggleFloating, "macwindow", "플로팅 토글"},
    {RingAction::Park, "archivebox", "버블 보관"},
    {RingAction::AskAgent, "sparkles", "에이전트에게\n묻기"},
    {RingAction::Close, "xmark", "닫기"},
    {RingAction::Cancel, "arrow.counterclockwise", "취소 (Esc)"},
}};

double turnOf(int sector) {
    return sector * 2 * std::numbers::pi / kRingSectors;
}
PointD onRing(int sector, double radius) {
    return {kRingRadius + std::sin(turnOf(sector)) * radius, kRingRadius - std::cos(turnOf(sector)) * radius};
}

// The sector that points up, as a segment of the ring with even gaps to its neighbors
ipr::Path wedgePath() {
    constexpr double kInner = kRingHub + 8, kOuter = kRingRadius - 6, kGap = 3, kCorner = 12;
    ipr::Path path;
    const double half = std::numbers::pi / kRingSectors;
    const auto point = [](double radius, double angle) {
        return ipr::path::Vec2{kRingRadius + std::sin(angle) * radius, kRingRadius - std::cos(angle) * radius};
    };
    const double inner = half - std::asin(kGap / 2 / kInner), outer = half - std::asin(kGap / 2 / kOuter);
    const auto arc = [&](double radius, double from, double to) {
        constexpr int kSteps = 4;
        const double step = (to - from) / kSteps, k = 4.0 / 3 * std::tan(step / 4) * radius;
        for (int index = 0; index < kSteps; ++index) {
            const double a = from + step * index, b = a + step;
            const auto start = point(radius, a), end = point(radius, b);
            path.addCurveToPoint(end, {start.x + std::cos(a) * k, start.y + std::sin(a) * k}, {end.x - std::cos(b) * k, end.y - std::sin(b) * k});
        }
    };
    const double outerCut = kCorner / kOuter, innerCut = kCorner / 2 / kInner;
    path.moveToPoint(point(kInner + kCorner / 2, -inner));
    path.addLineToPoint(point(kOuter - kCorner, -outer));
    path.addQuadCurveToPoint(point(kOuter, -outer + outerCut), point(kOuter, -outer));
    arc(kOuter, -outer + outerCut, outer - outerCut);
    path.addQuadCurveToPoint(point(kOuter - kCorner, outer), point(kOuter, outer));
    path.addLineToPoint(point(kInner + kCorner / 2, inner));
    path.addQuadCurveToPoint(point(kInner, inner - innerCut), point(kInner, inner));
    arc(kInner, inner - innerCut, -inner + innerCut);
    path.addQuadCurveToPoint(point(kInner + kCorner / 2, -inner), point(kInner, -inner));
    path.closeSubpath();
    return path;
}

class WedgeView final : public View {
    public:
    WedgeView() {
        setUserInteractionEnabled(false);
        shape_->setPath(wedgePath().data());
        layer()->addSublayer(shape_);
        shape_->setFrame({0, 0, kSize, kSize});
    }
    void setColor(const Color &color) {
        color_ = color;
        shape_->setFillColor(color_.components(traitCollection()));
    }
    void turnTo(int sector) { setTransform(ipr::Transform3D::rotation(turnOf(sector), 0, 0, 1)); }

    protected:
    void traitCollectionDidChange(const TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        shape_->setFillColor(color_.components(traitCollection()));
    }

    private:
    std::shared_ptr<ipr::ShapeLayer> shape_ = std::make_shared<ipr::ShapeLayer>();
    Color color_ = color::accent();
};
} // namespace

struct SpatialRingPanel::Impl {
    Impl(SpatialRingPanel &panel, ShellContext &shell)
        : owner(panel), context(shell), later(shell.app.loop()), overlay(shell, "os-spatial-ring") {
        overlay.setTrimAfterEnter(true);
        overlay.onWillHide = [this] {
            // A closed ring keeps nothing of the window it was for
            if (hubIcon) {
                hubIcon->setPicture(nullptr);
            }
            target = {};
        };
        overlay.onHidden = [this] { notify(false); };
    }

    SpatialRingPanel &owner;
    ShellContext &context;
    ui::Later later;
    ui::Overlay overlay;
    bool built = false;
    std::shared_ptr<VisualEffectView> disc;
    std::shared_ptr<WedgeView> wedge;
    std::shared_ptr<View> hub;
    std::shared_ptr<ui::IconView> hubIcon;
    struct SectorView {
        Item item{};
        std::shared_ptr<ui::IconView> icon;
        std::shared_ptr<Label> label, digit;
    };
    std::array<SectorView, kRingSectors> views;

    std::optional<os_services::HyprWindow> target;
    PointD place;
    int selected = -1;
    bool fromPointer = false, announced = false;

    void ensureBuilt() {
        if (built) {
            return;
        }
        built = true;
        disc = ui::glass(kRingRadius, true);
        wedge = std::make_shared<WedgeView>();
        hub = ui::plate(30, color::subtle());
        hubIcon = ui::IconView::create();

        const auto root = overlay.root();
        root->addSubview(disc);
        disc->setUserInteractionEnabled(false); // the ring is worked out from where the pointer is
        overlay.setGlassProfile(disc, wayland::GlassProfile::Clear);
        const auto &content = disc->contentView();
        wedge->setAlpha(0);
        wedge->setFrame({0, 0, kSize, kSize});
        content->addSubview(wedge);
        hub->setFrame({kRingRadius - 30, kRingRadius - 30, 60, 60});
        content->addSubview(hub);
        hubIcon->setFrame({14, 14, 32, 32});
        hub->addSubview(hubIcon);
        for (size_t index = 0; index < kItems.size(); ++index) {
            const Item &item = kItems[index];
            const int sector = ringSector(item.action);
            auto &view = views[size_t(sector)];
            view.item = item;
            view.icon = ui::IconView::create();
            view.icon->setSymbol(item.symbol, 19);
            view.label = ui::label(item.label, 11.5, FontWeight::Semibold, color::ink());
            view.digit = ui::label(std::to_string(index + 1), 10.5, FontWeight::Semibold, color::secondary());
            const bool twoLines = std::string_view(item.label).find('\n') != std::string_view::npos;
            view.label->setNumberOfLines(0);
            const PointD at = onRing(sector, kRingItemRadius - (twoLines ? 6 : 0));
            const PointD digit = onRing(sector, kDigitRadius);
            const double height = twoLines ? 30 : 16;
            view.icon->setFrame({ui::snap(at.x - 14), ui::snap(at.y - 12 - height / 2), 28, 24});
            view.label->setFrame({ui::snap(at.x - 44), ui::snap(at.y + 14 - height / 2), 88, height});
            view.digit->setFrame({ui::snap(digit.x - 10), ui::snap(digit.y - 7), 20, 14});
            for (const std::shared_ptr<View> &part : std::initializer_list<std::shared_ptr<View>>{view.icon, view.label, view.digit}) {
                content->addSubview(part);
            }
        }
        root->onPointerMove = [this](PointD at) { point(at); };
        root->onPointerInside = [this](bool inside) {
            if (!inside && fromPointer) {
                select(-1);
            }
        };
        root->onBackgroundTap = [this](ui::Button button, PointD at) {
            const int sector = ringSector(at.x - place.x, at.y - place.y);
            later.run([this, sector, button] {
                sector >= 0 && button == ui::Button::Left ? run(sector) : finish({});
            });
        };
        overlay.setKeyHandler([this](const wayland::KeyInput &event) {
            key(event);
            return true;
        });
    }

    void notify(bool open) {
        if (std::exchange(announced, open) != open && owner.onOpenChanged) {
            owner.onOpenChanged(open);
        }
    }

    bool usable(int sector) const { return target || !ringActionNeedsWindow(ringAction(sector)); }

    void open(std::optional<PointD> at) {
        ensureBuilt();
        wayland::OutputInfo output = ui::outputInfo(context.app, ui::focusedOutput(context));
        for (const auto &candidate : context.app.outputs()) {
            const RectD area{candidate.position.x, candidate.position.y, double(candidate.size.width), double(candidate.size.height)};
            if (at && at->x >= area.x && at->x < area.right() && at->y >= area.y && at->y < area.bottom()) {
                output = candidate;
                at = PointD{at->x - area.x, at->y - area.y};
                break;
            }
        }
        const SizeD size = ui::sizeOf(output);
        if (at && (at->x < 0 || at->y < 0 || at->x > size.width || at->y > size.height)) {
            at.reset();
        }
        place = ringCenter(at, size);

        auto *hypr = context.services.hypr;
        const auto *active = hypr ? hypr->activeWindow() : nullptr;
        target = active ? std::optional(*active) : std::nullopt;
        showTarget();
        selected = -1;
        fromPointer = false;
        for (int sector = 0; sector < kRingSectors; ++sector) {
            paint(sector);
        }
        overlay.setAppearance(context.uiStyle());
        View::performWithoutAnimation([this] {
            wedge->setAlpha(0);
            ui::place(*disc, {place.x - kRingRadius, place.y - kRingRadius, kSize, kSize});
            overlay.root()->setAlpha(0);
            disc->setTransform(ipr::Transform3D::scale(0.9, 0.9));
        });
        overlay.open(output.name, kEnter, [this] {
            overlay.root()->setAlpha(1);
            disc->setTransform(ipr::Transform3D::identity);
        });
        notify(true);
    }

    void showTarget() {
        auto *apps = context.services.apps;
        const auto *app = target && apps ? apps->forWindowClass(target->appClass) : nullptr;
        auto picture = app ? ui::toImage(apps->icon(*app, int(std::lround(32 * ui::displayScale()))), ui::displayScale()) : nullptr;
        if (picture) {
            hubIcon->setPicture(picture);
        } else {
            hubIcon->setSymbol(target ? "macwindow" : "xmark", 17);
        }
        auto &maximize = views[size_t(ringSector(RingAction::Maximize))];
        ui::setText(*maximize.label, target && target->maximized ? "이전 크기" : "최대화");
    }

    void paint(int sector) {
        auto &view = views[size_t(sector)];
        const bool on = sector == selected;
        view.icon->setTint(on ? color::onAccent() : color::ink());
        view.label->setTextColor(on ? color::onAccent() : color::ink());
        view.digit->setTextColor(on ? color::onAccent() : color::secondary());
        const double alpha = usable(sector) ? 1 : 0.35;
        for (View *part : std::initializer_list<View *>{view.icon.get(), view.label.get(), view.digit.get()}) {
            part->setAlpha(alpha);
        }
    }

    void select(int sector) {
        if (sector >= 0 && !usable(sector)) {
            sector = -1;
        }
        const int before = std::exchange(selected, sector);
        if (before == sector) {
            return;
        }
        if (before >= 0) {
            paint(before);
        }
        if (sector < 0) {
            View::animate(0.1, [this] { wedge->setAlpha(0); });
            return;
        }
        paint(sector);
        const auto turn = [&] {
            wedge->setColor(ringAction(sector) == RingAction::Close ? color::red() : color::accent());
            wedge->turnTo(sector);
        };
        // To a neighbor it glides, elsewhere it appears
        const int distance = std::abs(before - sector);
        const bool neighbor = before >= 0 && (distance == 1 || distance == kRingSectors - 1);
        neighbor ? void(View::animate(0.09, turn)) : View::performWithoutAnimation(turn);
        View::animate(0.08, [this] { wedge->setAlpha(1); });
    }

    void point(PointD at) {
        if (!overlay.isOpen()) {
            return;
        }
        const int sector = ringSector(at.x - place.x, at.y - place.y);
        // The pointer rests on the hub when the ring opens and must not undo what the keys selected
        if (sector >= 0 || fromPointer) {
            fromPointer = true;
            select(sector);
        }
    }

    void key(const wayland::KeyInput &event) {
        if (!event.pressed || !overlay.isOpen()) {
            return;
        }
        const auto turn = [this](Arrow arrow) {
            fromPointer = false;
            int next = selected;
            do {
                next = turnRing(next, arrow);
            } while (!usable(next) && next != turnRing(next, arrow));
            select(next);
        };
        constexpr uint32_t kFirstDigit = 2; // KEY_1, whatever the layout or the input method types with it
        if (event.keycode >= kFirstDigit && event.keycode < kFirstDigit + kItems.size()) {
            const int sector = ringSector(kItems[event.keycode - kFirstDigit].action);
            select(sector);
            later.run([this, sector] { run(sector); });
            return;
        }
        switch (event.keysym) {
            case XKB_KEY_Left: turn(Arrow::Left); break;
            case XKB_KEY_Right: turn(Arrow::Right); break;
            case XKB_KEY_Up: turn(Arrow::Up); break;
            case XKB_KEY_Down: turn(Arrow::Down); break;
            case XKB_KEY_Return:
            case XKB_KEY_KP_Enter:
            case XKB_KEY_space:
                if (selected >= 0) {
                    later.run([this, sector = selected] { run(sector); });
                }
                break;
            case XKB_KEY_Escape: later.run([this] { finish({}); }); break;
            default: break;
        }
    }

    void finish(std::function<void()> after) {
        if (!overlay.isOpen()) {
            return;
        }
        overlay.close(kLeave, [this] {
            overlay.root()->setAlpha(0);
            disc->setTransform(ipr::Transform3D::scale(0.96, 0.96));
        }, std::move(after));
    }

    void run(int sector) {
        if (!overlay.isOpen() || !usable(sector)) {
            return;
        }
        const RingAction action = ringAction(sector);
        const std::string address = target ? target->address : "";
        const bool maximized = target && target->maximized;
        finish([this, action, address, maximized] {
            if (action == RingAction::Cancel) {
                return;
            }
            if (action == RingAction::AskAgent) {
                if (context.actions.openQuickAgent) {
                    context.actions.openQuickAgent("");
                }
                return;
            }
            auto *hypr = context.services.hypr;
            if (!hypr) {
                return;
            }
            switch (action) {
                case RingAction::SnapLeft: hypr->snapWindow(SnapZone::Left, address); break;
                case RingAction::SnapRight: hypr->snapWindow(SnapZone::Right, address); break;
                case RingAction::Maximize: hypr->snapWindow(maximized ? SnapZone::Restore : SnapZone::Maximize, address); break;
                case RingAction::ToggleFloating: hypr->toggleFloating(address); break;
                case RingAction::Park: hypr->parkToBubble(address); break;
                case RingAction::Close: hypr->closeWindow(address); break;
                case RingAction::AskAgent:
                case RingAction::Cancel: break;
            }
        });
    }
};

SpatialRingPanel::SpatialRingPanel(ShellContext &context) : impl_(std::make_unique<Impl>(*this, context)) {}
SpatialRingPanel::~SpatialRingPanel() = default;

void SpatialRingPanel::openAt(int x, int y) {
    isOpen() ? close() : impl_->open(PointD{double(x), double(y)});
}
void SpatialRingPanel::close() {
    impl_->finish({});
}
bool SpatialRingPanel::isOpen() const {
    return impl_->overlay.isOpen();
}
void SpatialRingPanel::setAppearance(bool lightMode) {
    impl_->overlay.setAppearance(lightMode ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
}
void SpatialRingPanel::setVisible(bool visible) {
    if (visible && !isOpen()) {
        impl_->open(std::nullopt);
    } else if (!visible) {
        close();
    }
}
void SpatialRingPanel::shutdown() {
    impl_->overlay.closeNow();
}
PointD SpatialRingPanel::center() const {
    return impl_->place;
}
LinuxHost &SpatialRingPanel::host() const {
    return impl_->overlay.host();
}

} // namespace os_shell::bar
