// Eight pieces of glass around the hand and one that lets go. The desktop shows between them.
#include "os_shell/bar/spatial_ring_panel.hpp"

#include "ui.hpp"

#include <linux/input-event-codes.h>

#include <array>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <utility>

namespace os_shell::bar {
namespace {

using namespace uiui;

constexpr double kPetal = kRingItem, kHub = 2 * kRingHub, kDiameter = 2 * kRingRadius;
constexpr double kStep = 2 * std::numbers::pi / kRingSectors;
constexpr double kStill = 1.5; // as far as a pointer may be off that did not move
const ipr::Rect kDisc{0, 0, kDiameter, kDiameter};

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

// One circle of glass and what lies in it
struct Petal {
    std::shared_ptr<VisualEffectView> card = ui::glass(kPetal / 2);
    std::shared_ptr<View> pill = ui::pill(kPetal / 2 - ui::kInset, true);
    std::shared_ptr<ui::IconView> glyph;
    std::shared_ptr<Label> word;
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
    void build(const os_services::HyprWindow *window, const std::function<void(int)> &pick) {
        setFrame(kDisc);
        for (int i = 0; i < kRingSectors; ++i) {
            auto &petal = petals_[size_t(i)];
            const auto action = ringAction(i);
            const auto what = command(action, window);
            petal.frame = {ui::snap(bearing(i, kRingItemRadius).x - kPetal / 2), ui::snap(bearing(i, kRingItemRadius).y - kPetal / 2), kPetal, kPetal};
            petal.available = window || !ringActionNeedsWindow(action);
            ui::place(*petal.card, petal.frame);
            petal.card->setUserInteractionEnabled(false);
            addSubview(petal.card);
            const auto &color = petal.available ? ui::color::ink() : ui::color::faint();
            petal.pill->setFrame({ui::kInset, ui::kInset, kPetal - 2 * ui::kInset, kPetal - 2 * ui::kInset});
            petal.glyph = ui::IconView::create(what.symbol, 17, ImageSymbolWeight::Semibold);
            petal.glyph->setTint(color);
            petal.glyph->setFrame({(kPetal - 28) / 2, 11, 28, 22});
            petal.word = ui::label(what.word, 11.5, FontWeight::Medium, color);
            petal.word->setFrame({5, 34, kPetal - 10, 16});
            for (const auto &view : std::initializer_list<std::shared_ptr<View>>{petal.pill, petal.glyph, petal.word}) ui::lay(*petal.card, view);
            lines_[size_t(i)] = petal.available ? what.line : "열린 창이\n없어요";
            dress(i);
        }
        hub_ = ui::glass(kRingHub);
        hub_->setUserInteractionEnabled(false);
        ui::place(*hub_, {kRingRadius - kRingHub, kRingRadius - kRingHub, kHub, kHub});
        addSubview(hub_);
        line_ = ui::label("취소", 11.5, FontWeight::Semibold, ui::color::ink());
        line_->setNumberOfLines(2);
        line_->setFrame({4, (kHub - 34) / 2, kHub - 8, 34});
        ui::lay(*hub_, line_);

        for (int i = 0; i < kRingSectors; ++i) {
            auto button = std::make_shared<SectorButton>(i);
            ui::place(*button, petals_[size_t(i)].frame);
            button->setEnabled(petals_[size_t(i)].available);
            button->setAction([pick, i](auto) { pick(i); });
            addSubview(button);
        }
        auto cancel = std::make_shared<HubButton>();
        cancel->setFrame({kRingRadius - kRingHub, kRingRadius - kRingHub, kHub, kHub});
        cancel->setAction([pick](auto) { pick(-1); });
        addSubview(cancel);
    }

    bool pointInside(ipr::Point at) const override { return std::hypot(at.x - kRingRadius, at.y - kRingRadius) <= kRingRadius; }

    // What it says and what it would do change at once
    void select(int sector) {
        const int before = std::exchange(selected_, sector);
        if (before == sector) {
            return;
        }
        for (const int changed : {before, sector}) {
            if (changed >= 0) {
                dress(changed);
            }
        }
        ui::setText(*line_, sector < 0 ? "취소" : lines_[size_t(sector)]);
    }

    int selection() const { return selected_; }

    private:
    void dress(int sector) {
        const auto &petal = petals_[size_t(sector)];
        const bool lit = sector == selected_ && petal.available;
        petal.pill->setHidden(!lit);
        petal.word->setFont(Font::systemFont(11.5, lit ? FontWeight::Semibold : FontWeight::Medium));
    }

    std::array<Petal, kRingSectors> petals_;
    std::array<std::string, kRingSectors> lines_;
    std::shared_ptr<VisualEffectView> hub_;
    std::shared_ptr<Label> line_;
    int selected_ = -1;
};

} // namespace

struct SpatialRingPanel::Impl {
    Impl(SpatialRingPanel &panel, ShellContext &context) : owner(panel), context(context), overlay(context, "os-spatial-ring") {
        overlay.setKeyHandler([this](const auto &key) { return handle(key); });
        const auto root = overlay.root();
        root->onPointerMove = [this](PointD point) {
            // It opens around the pointer, or beside it at the edge of the screen. Nothing is chosen until the hand moves:
            // the compositor tells the place once more, and in fractions.
            if (!overlay.isOpen() || !ring) {
                return;
            }
            if (!moved && !resting) {
                resting = point;
            }
            moved = moved || std::hypot(point.x - resting->x, point.y - resting->y) >= kStill;
            if (moved) {
                ring->select(ringSector(point.x - origin.x, point.y - origin.y));
            }
        };
        root->onPointerInside = [this](bool inside) {
            if (!inside && ring) {
                ring->select(-1);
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
        resting = point;
        moved = false;
        auto *hypr = context.services.hypr;
        const auto *window = hypr ? hypr->activeWindow() : nullptr;
        address = window ? window->address : "";
        ring = std::make_shared<Ring>();
        ring->build(window, [this](int sector) { activate(sector); });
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
        // What was chosen last still happens, but for the agent: its panel would come up below the ring
        reopening = true;
        overlay.open(output.name, .16, [this] { overlay.root()->setAlpha(1); });
        reopening = false;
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
                if (context.actions.openQuickAgent && !reopening) {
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
                ring->select(sector);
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
        overlay.close(.11, [this] { overlay.root()->setAlpha(0); }, std::move(after));
        notify(false);
    }

    SpatialRingPanel &owner;
    ShellContext &context;
    ui::Overlay overlay;
    ui::Connections listeners;
    std::shared_ptr<Ring> ring;
    PointD origin;
    std::optional<PointD> at, resting; // where it was asked for, and where the pointer is until the hand moves
    std::string address;
    bool announced = false, moved = false, reopening = false;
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
uiui::LinuxHost *SpatialRingPanel::hostIfCreated() const { return impl_->overlay.hostIfCreated(); }
uint64_t SpatialRingPanel::retiredFrames() const { return impl_->overlay.retiredFrames(); }

} // namespace os_shell::bar
