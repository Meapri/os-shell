#include "os_shell/menus/session_menu_panel.hpp"

#include "kit.hpp"
#include "panel_surface.hpp"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <array>

namespace os_shell {

using namespace uiui;
using namespace menus;
namespace wl = uiui::wayland;

namespace {
constexpr wl::Size kSize{520, 128};
constexpr double kRadius = 26;
constexpr double kTileWidth = 96;
constexpr double kTileHeight = 108;
constexpr double kCircle = 54;
// A double click is not a confirmation
constexpr double kConfirmDelay = 0.35;

struct Action {
    const char *symbol;
    const char *title;
    bool confirms;
    void (os_services::SystemControlService::*run)();
};
using System = os_services::SystemControlService;
constexpr std::array<Action, 5> kActions{{
    {"lock", "잠금", false, &System::lockScreen},
    {"moon", "절전", false, &System::suspend},
    {"rectangle.portrait.and.arrow.right", "로그아웃", true, &System::logOut},
    {"arrow.clockwise", "다시 시작", true, &System::reboot},
    {"power", "종료", true, &System::powerOff},
}};

wl::LayerConfig layerConfig() {
    return {
        .nameSpace = "os-session",
        .output = {},
        .layer = wl::Layer::Overlay,
        .anchors = wl::AnchorNone,
        .size = kSize,
        .exclusiveZone = 0,
        .margins = {},
        .keyboard = wl::KeyboardInteractivity::Exclusive,
    };
}
} // namespace

struct SessionMenuPanel::Impl {
    struct Item {
        std::shared_ptr<Tile> tile = Tile::create(18);
        std::shared_ptr<View> circle = makeFill(ink::subtle(), kCircle / 2);
        std::shared_ptr<ImageView> icon = makeSymbol(ink::primary());
        std::shared_ptr<Label> title = makeLabel(12.5, FontWeight::Medium, ink::primary(), TextAlignment::Center);
    };

    struct Ui {
        std::array<Item, kActions.size()> items;
    };

    ShellContext &context;
    std::unique_ptr<PanelSurface> surface;
    std::unique_ptr<Ui> ui;
    std::optional<bool> appearanceOverride;
    size_t selected = 0;
    std::optional<size_t> pending; // waits for its second press
    double pendingSince = 0;

    explicit Impl(ShellContext &shell) : context(shell) {}

    void ensureSurface() {
        if (surface) return;
        ui = std::make_unique<Ui>();
        std::shared_ptr<VisualEffectView> glass;
        surface = std::make_unique<PanelSurface>(context, layerConfig(), [&](View &root) {
            glass = makeGlass(kRadius, GlassEffectStyle::Clear);
            glass->setFrame({0, 0, double(kSize.width), double(kSize.height)});
            root.addSubview(glass);
            for (size_t i = 0; i < ui->items.size(); ++i) {
                Item &item = ui->items[i];
                item.tile->setFrame({20 + double(i) * kTileWidth, 10, kTileWidth, kTileHeight});
                const ipr::Rect circle{(kTileWidth - kCircle) / 2, 13, kCircle, kCircle};
                item.circle->setFrame(circle);
                item.icon->setFrame(circle);
                item.icon->setImage(symbol(kActions[i].symbol, 21));
                item.title->setFrame({2, 77, kTileWidth - 4, 18});
                for (const auto &view : std::initializer_list<std::shared_ptr<View>>{item.circle, item.icon, item.title})
                    item.tile->addSubview(view);
                item.tile->onClick = [this, i](bool secondary) {
                    if (!secondary) activate(i);
                };
                item.tile->onHover = [this, i](std::optional<ipr::Point> point) {
                    if (point && i != selected) select(i);
                };
                glass->contentView()->addSubview(item.tile);
            }
        });
        surface->host().setGlassProfile(glass, wl::GlassProfile::Clear);
        surface->host().setKeyHandler([this](const wl::KeyInput &key) { return handleKey(key); });
        if (appearanceOverride) surface->setAppearance(*appearanceOverride);
        update();
    }

    void open() {
        ensureSurface();
        if (surface->isPresented()) return;
        select(0);
        surface->present();
    }

    void select(size_t index) {
        selected = index;
        pending.reset();
        update();
    }

    void update() {
        for (size_t i = 0; i < ui->items.size(); ++i) {
            const Item &item = ui->items[i];
            const bool asks = pending == i, last = i + 1 == ui->items.size();
            item.tile->setMarked(i == selected);
            item.circle->setBackgroundColor(asks ? last ? ink::red() : ink::accent() : ink::subtle());
            item.icon->setTintColor(asks ? ink::white() : ink::primary());
            item.title->setText(asks ? "한 번 더 누르기" : kActions[i].title);
        }
    }

    void activate(size_t index) {
        if (!surface || !surface->isPresented()) return;
        if (index != selected) select(index);
        const double now = wl::monotonicSeconds();
        if (kActions[index].confirms && pending != index) {
            pending = index;
            pendingSince = now;
            update();
            return;
        }
        if (kActions[index].confirms && now - pendingSince < kConfirmDelay) return;
        // Off the screen first: it would be what the user finds after waking up
        surface->dismiss([system = context.services.system, run = kActions[index].run] {
            if (system) (system->*run)();
        });
    }

    bool handleKey(const wl::KeyInput &key) {
        if (!key.pressed || !surface || !surface->isPresented()) return false;
        if (key.modifiers & (wl::ModifierControl | wl::ModifierAlt | wl::ModifierLogo)) return false;
        const bool back = (key.modifiers & wl::ModifierShift) || key.keysym == XKB_KEY_ISO_Left_Tab;
        const auto move = [this](size_t delta) { select((selected + delta) % ui->items.size()); };
        switch (key.keysym) {
            case XKB_KEY_Left:
            case XKB_KEY_Up: move(ui->items.size() - 1); return true;
            case XKB_KEY_Right:
            case XKB_KEY_Down: move(1); return true;
            case XKB_KEY_Tab:
            case XKB_KEY_ISO_Left_Tab: move(back ? ui->items.size() - 1 : 1); return true;
            default: break;
        }
        if (key.repeats) return true; // holding a key never confirms
        if (key.keysym == XKB_KEY_Escape) surface->dismiss();
        else if (key.keysym == XKB_KEY_Return || key.keysym == XKB_KEY_KP_Enter || key.keysym == XKB_KEY_space)
            activate(selected);
        else if (key.keysym >= XKB_KEY_1 && key.keysym < XKB_KEY_1 + ui->items.size()) activate(key.keysym - XKB_KEY_1);
        else return false;
        return true;
    }
};

SessionMenuPanel::SessionMenuPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
SessionMenuPanel::~SessionMenuPanel() = default;

void SessionMenuPanel::open() {
    if (impl_) impl_->open();
}
void SessionMenuPanel::close() {
    if (impl_ && impl_->surface) impl_->surface->dismiss();
}
void SessionMenuPanel::toggle() { isVisible() ? close() : open(); }
void SessionMenuPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->appearanceOverride = lightMode;
    if (impl_->surface) impl_->surface->setAppearance(lightMode);
}
void SessionMenuPanel::setVisible(bool visible) { visible ? open() : close(); }
bool SessionMenuPanel::isVisible() const { return impl_ && impl_->surface && impl_->surface->isPresented(); }
void SessionMenuPanel::shutdown() { impl_.reset(); }
LinuxHost *SessionMenuPanel::host() const { return impl_ && impl_->surface ? &impl_->surface->host() : nullptr; }

} // namespace os_shell
