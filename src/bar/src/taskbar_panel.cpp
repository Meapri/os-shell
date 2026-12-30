#include "os_shell/bar/taskbar_panel.hpp"

#include "menu_popup.hpp"
#include "ui.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <map>
#include <set>

namespace os_shell::bar {

using namespace uiui;
using namespace std::chrono_literals;
using os_services::HyprWindow;
using os_services::MenuItem;
using ui::Button;
using ui::IconView;
using ui::Pressable;
namespace color = ui::color;

namespace {
constexpr double kBacking = 38;            // the lit square of a tile
constexpr double kSlot = 44, kSlotMinimum = 36;
constexpr double kRailSlot = 42, kRailSlotMinimum = 34;
constexpr double kIcon = 24;
constexpr double kTraySlot = 28;
constexpr double kPill = 34;               // across: the lit area of the wide buttons
constexpr double kPadding = 6;             // from the bar's ends
constexpr double kDivider = 11;
constexpr double kClusterGap = 10;
constexpr double kSliver = 6;
constexpr size_t kPins = 8, kTrayItems = 8, kRailTrayItems = 3;

constexpr auto kSlideIn = 0.34, kSlideOut = 0.2;
constexpr auto kRevealGrace = 900ms, kLeaveGrace = 340ms;
constexpr auto kTipDelay = 450ms, kTipLinger = 120ms;

std::tm localNow(long *nanoseconds = nullptr) {
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    tzset(); // the time zone may have changed while the shell runs
    std::tm local{};
    localtime_r(&now.tv_sec, &local);
    if (nanoseconds) {
        *nanoseconds = now.tv_nsec;
    }
    return local;
}

bool samePicture(const os_services::ImagePtr &a, const os_services::ImagePtr &b) {
    return a == b || (a && b && a->width == b->width && a->height == b->height && a->pixels == b->pixels);
}

RectD centered(const RectD &area, double width, double height) {
    return {area.x + ui::snap((area.width - width) / 2), area.y + ui::snap((area.height - height) / 2), width, height};
}

// A square button: a symbol, or an app with the mark of its windows
class Tile final : public Pressable {
    public:
    Tile() : Pressable(10) {
        monogramPlate_->setHidden(true);
        content()->addSubview(monogramPlate_);
        monogramPlate_->addSubview(monogram_);
        content()->addSubview(icon_);
        content()->addSubview(indicator_);
        indicator_->setAlpha(0);
    }

    std::string key; // of the app
    AppGroup group;
    std::shared_ptr<const uiui::Image> shownImage;
    const std::shared_ptr<IconView> &icon() const { return icon_; }

    void setEdge(BarEdge edge) {
        if (edge_ != edge) {
            edge_ = edge;
            setNeedsLayout();
        }
    }
    void setMonogram(const std::string &text) {
        monogramPlate_->setHidden(text.empty());
        ui::setText(*monogram_, text);
    }
    void setWindows(bool running, bool focused, bool urgent) {
        const double extent = focused ? 16 : urgent ? 10 : 6;
        const Color &tint = focused || urgent ? color::accent() : color::muted();
        if (running == running_ && extent == extent_ && focused == focused_) {
            return;
        }
        running_ = running;
        focused_ = focused;
        extent_ = extent;
        setEngaged(focused);
        View::animateSpring(0.3, 0.2, 0, 0, {}, [&] {
            indicator_->setBackgroundColor(tint);
            indicator_->setAlpha(running ? 1 : 0);
            placeIndicator();
        });
    }

    protected:
    void layoutSubviews() override {
        const auto size = bounds().size;
        const RectD area{0, 0, size.width, size.height};
        const bool rail = edge_ == BarEdge::Left || edge_ == BarEdge::Right;
        const double along = std::min(kBacking, (rail ? size.height : size.width) - 2);
        setBackingFrame(ui::rect(centered(area, rail ? kBacking : along, rail ? along : kBacking)));
        Pressable::layoutSubviews();
        // The mark is on the edge's side; the icon makes room for it
        RectD icon = centered(area, kIcon, kIcon);
        if (!key.empty()) {
            const double lift = 2;
            icon.x += edge_ == BarEdge::Left ? lift : edge_ == BarEdge::Right ? -lift : 0;
            icon.y += edge_ == BarEdge::Top ? lift : edge_ == BarEdge::Bottom ? -lift : 0;
        }
        ui::place(*icon_, icon);
        ui::place(*monogramPlate_, icon);
        ui::place(*monogram_, {0, 0, kIcon, kIcon});
        placeIndicator();
    }

    private:
    void placeIndicator() {
        const auto size = bounds().size;
        const bool rail = edge_ == BarEdge::Left || edge_ == BarEdge::Right;
        RectD frame = centered({0, 0, size.width, size.height}, rail ? 3 : extent_, rail ? extent_ : 3);
        const double offset = kBacking / 2 - 2.5;
        frame.x += edge_ == BarEdge::Left ? -offset : edge_ == BarEdge::Right ? offset : 0;
        frame.y += edge_ == BarEdge::Top ? -offset : edge_ == BarEdge::Bottom ? offset : 0;
        ui::place(*indicator_, frame);
    }

    std::shared_ptr<IconView> icon_ = IconView::create();
    std::shared_ptr<View> monogramPlate_ = ui::plate(7, color::pressed());
    std::shared_ptr<Label> monogram_ = ui::label("", 13, FontWeight::Semibold, color::ink());
    std::shared_ptr<View> indicator_ = ui::plate(1.5, color::muted());
    BarEdge edge_ = BarEdge::Bottom;
    bool running_ = false, focused_ = false;
    double extent_ = 6;
};

// One workspace: a numbered pill while active or under the pointer, otherwise a dot
class SpaceView final : public Pressable {
    public:
    explicit SpaceView(int id) : Pressable(6), number_(ui::label(std::to_string(id), 11, FontWeight::Semibold, color::ink())) {
        setHoverColor(color::clear());
        content()->addSubview(pill_);
        content()->addSubview(number_);
        number_->setAlpha(0);
    }
    void setState(bool active, bool occupied, bool rail) {
        if (active == active_ && occupied == occupied_ && rail == rail_ && laidOut_) {
            return;
        }
        active_ = active;
        occupied_ = occupied;
        rail_ = rail;
        update(true);
    }
    bool isActive() const { return active_; }
    double extent() const { return active_ ? 30 : 20; }

    protected:
    void appearanceDidChange() override { update(true); }
    void layoutSubviews() override {
        Pressable::layoutSubviews();
        View::performWithoutAnimation([this] {
            const auto size = bounds().size;
            ui::place(*number_, {0, 0, size.width, size.height});
        });
        update(!std::exchange(laidOut_, true) ? false : true);
    }

    private:
    void update(bool animated) {
        const auto size = bounds().size;
        const bool numbered = active_ || hovered();
        const double along = active_ ? 25 : numbered ? 18 : occupied_ ? 6 : 4;
        const double across = numbered ? 18 : along;
        const auto change = [&] {
            ui::place(*pill_, centered({0, 0, size.width, size.height}, rail_ ? across : along, rail_ ? along : across));
            pill_->layer()->setCornerRadius(numbered ? 7 : along / 2);
            pill_->setBackgroundColor(active_     ? color::accent()
                                      : numbered  ? color::pressed()
                                      : occupied_ ? color::muted()
                                                  : color::pressed());
            number_->setAlpha(numbered ? 1 : 0);
        };
        number_->setTextColor(active_ ? color::onAccent() : color::ink());
        animated ? void(View::animateSpring(0.28, 0.1, 0, 0, {}, change)) : View::performWithoutAnimation(change);
    }

    std::shared_ptr<View> pill_ = ui::plate(3, color::muted());
    std::shared_ptr<Label> number_;
    bool active_ = false, occupied_ = false, rail_ = false, laidOut_ = false;
};
} // namespace

struct TaskbarPanel::Impl {
    Impl(ShellContext &shell, std::string wantedOutput)
        : context(shell), output(std::move(wantedOutput)), later(shell.app.loop()), menu(shell),
          clockTimer(shell.app.loop(), [this] { tick(); }), graceTimer(shell.app.loop(), [this] { evaluate(); }),
          hideTimer(shell.app.loop(), [this] { finishHide(); }), tipTimer(shell.app.loop(), [this] { updateTip(); }) {
        buildViews();
        const auto info = outputInfo();
        output = info.name;
        outputSize = ui::sizeOf(info);
        prefs = readPrefs();
        geometry = barGeometry(parseEdge(prefs.edge), prefs.autoHide, outputSize);

        host = LinuxHost::createPanel(context.app, barConfig(), context.makeBackend(), [this] { return ui::controllerFor(root); });
        ui::enableHover(*host);
        host->setAppearance(context.uiStyle());
        host->setGlassProfile(bar, wayland::GlassProfile::Clear);
        host->setGlassProfile(tip, wayland::GlassProfile::Clear);
        host->setClosedHandler([this] { later.run([this] { outputLost(); }); });

        menu.loadIcon = [this](const std::string &name, int size) {
            return context.services.apps ? context.services.apps->icons().load(name, size) : nullptr;
        };
        applyGeometry();
        connect();
        sync();
        evaluate();
    }

    ~Impl() {
        if (context.services.hypr) {
            context.services.hypr->setReserved({});
        }
    }

    // ---- Views ----

    ShellContext &context;
    std::string output;
    SizeD outputSize;
    os_services::BarPrefs prefs;
    BarGeometry geometry;
    ui::Later later;

    std::shared_ptr<ui::RootView> root = ui::RootView::create(), sensorRoot;
    std::shared_ptr<VisualEffectView> bar = ui::glass(kBarCornerRadius), tip = ui::glass(11);
    // Fades the tooltip: UiUi takes the opacity of compositor glass from its parents and misses its own
    std::shared_ptr<View> tipFade = std::make_shared<View>();
    std::shared_ptr<Label> tipLabel = ui::label("", 12, FontWeight::Medium, color::ink());

    std::shared_ptr<Pressable> agent, clock, status, ime, desktop, trayMore;
    std::shared_ptr<IconView> agentIcon = IconView::create();
    std::shared_ptr<Label> agentLabel, agentCount;
    std::shared_ptr<View> agentBadge;
    std::shared_ptr<View> spacesPlate;
    std::vector<std::shared_ptr<SpaceView>> spaces;
    std::shared_ptr<Tile> start, search, overview, more;
    std::shared_ptr<View> divider;
    std::vector<std::shared_ptr<Tile>> apps;
    struct TrayView {
        std::string key;
        std::shared_ptr<Pressable> view;
        std::shared_ptr<IconView> icon;
        os_services::ImagePtr picture;
    };
    std::vector<TrayView> tray;
    std::shared_ptr<View> imePlate;
    std::shared_ptr<Label> imeLabel;
    std::shared_ptr<IconView> wifiIcon = IconView::create(), volumeIcon = IconView::create(),
                              batteryIcon = IconView::create(), trayChevron = IconView::create();
    std::shared_ptr<Label> volumeLabel, batteryLabel;
    std::shared_ptr<Label> clockTop, clockBottom;
    std::shared_ptr<View> sliverLine;

    std::map<std::string, std::shared_ptr<const uiui::Image>> icons;
    double iconScale = 0;
    std::vector<AppGroup> lastAppGroups;
    int lastFocusedWorkspace = -1;
    std::optional<RectD> lastInputRect;
    std::optional<os_services::Insets> lastReserved;

    std::unique_ptr<LinuxHost> host, sensor;
    MenuPopup menu;
    std::string wantedMenu; // the tray item whose menu is on its way

    // ---- State ----

    enum Dirty : uint32_t {
        DirtyNone   = 0,
        DirtyHypr   = 1u << 0,
        DirtyApps   = 1u << 1,
        DirtyTray   = 1u << 2,
        DirtyAgent  = 1u << 3,
        DirtyStatus = 1u << 4,
        DirtyPanels = 1u << 5,
        DirtyClock  = 1u << 6,
        DirtyLayout = 1u << 7,
        DirtyAll    = 0xFFu,
    };

    bool enabled = true, pointerInside = false, shown = false, syncPosted = false, down = false;
    uint32_t dirtyMask = DirtyAll;
    std::set<PanelId> openPanels;
    wayland::Timer clockTimer, graceTimer, hideTimer, tipTimer;
    std::weak_ptr<Pressable> tipOwner; // under the pointer
    std::weak_ptr<Pressable> tipShownFor;
    ui::Connections connections; // last, so nothing calls into what is already gone

    wayland::OutputInfo outputInfo() const { return ui::outputInfo(context.app, output); }
    os_services::BarPrefs readPrefs() const {
        return context.services.system ? context.services.system->barPrefs() : os_services::BarPrefs{};
    }
    bool rail() const { return geometry.vertical; }

    template <typename Action, typename... Args> static void act(const Action &action, Args &&...args) {
        if (action) {
            action(std::forward<Args>(args)...);
        }
    }
    void toggle(PanelId panel) { act(context.actions.togglePanel, panel); }

    template <typename T> std::shared_ptr<T> wire(std::shared_ptr<T> view, std::function<void(Button)> tap) {
        auto *raw = view.get();
        // After the event: a tap may rebuild the bar or unmap it
        view->onTap = [this, tap = std::move(tap)](Button button) { later.run([this, tap, button] { hideTip(); tap(button); }); };
        view->onHover = [this, raw](bool inside) {
            hovered(std::static_pointer_cast<Pressable>(raw->shared_from_this()), inside);
        };
        view->onPress = [this](bool pressed) {
            if (pressed) {
                hideTip();
            } else {
                extendGrace(kLeaveGrace);
            }
        };
        bar->contentView()->addSubview(view);
        return view;
    }

    void buildViews() {
        root->addSubview(bar);
        root->addSubview(tipFade);
        tipFade->setAlpha(0);
        tipFade->setUserInteractionEnabled(false);
        tipFade->addSubview(tip);
        tip->contentView()->addSubview(tipLabel);

        root->reach = [this](ipr::Point at) {
            // The gap between the bar and its edge belongs to the bar
            const RectD &in = geometry.input, &b = geometry.bar;
            const bool ours = at.x >= in.x && at.x < in.right() && at.y >= in.y && at.y < in.bottom();
            return ours ? ipr::Point{std::clamp(at.x, b.x + 1, b.right() - 1), std::clamp(at.y, b.y + 1, b.bottom() - 1)} : at;
        };
        root->onPointerInside = [this](bool inside) {
            pointerInside = inside;
            if (inside) {
                refreshClock(); // it may be behind after a suspend
            } else {
                extendGrace(kLeaveGrace);
            }
            later.run([this] { evaluate(); });
        };
        root->onLayout = [this] { later.run([this] { outputResized(); }); };

        agent = wire(Pressable::create(11.0), [this](Button button) {
            if (button == Button::Right) {
                act(context.actions.openAgentHub, std::string());
            } else if (button == Button::Left) {
                act(context.actions.openQuickAgent, std::string());
            }
        });
        agentLabel = ui::label("에이전트", 12.5, FontWeight::Semibold, color::secondary(), TextAlignment::Left);
        agentCount = ui::label("", 10.5, FontWeight::Bold, color::onAccent());
        agentBadge = ui::plate(8, color::accent());
        agentBadge->addSubview(agentCount);
        for (const std::shared_ptr<View> &view : {std::shared_ptr<View>(agentIcon), std::shared_ptr<View>(agentLabel), agentBadge}) {
            agent->content()->addSubview(view);
        }

        spacesPlate = ui::plate(12, color::subtle());
        bar->contentView()->addSubview(spacesPlate);
        for (int id = 1; id <= os_services::kUserWorkspaces; ++id) {
            spaces.push_back(wire(Pressable::create<SpaceView>(id), [this, id](Button button) {
                if (button == Button::Left && context.services.hypr) {
                    context.services.hypr->focusWorkspace(id);
                }
            }));
            spaces.back()->tip = "데스크탑 " + std::to_string(id);
            spaces.back()->onScroll = [this](int steps) { later.run([this, steps] { walkSpaces(steps); }); };
        }

        const auto symbolTile = [this](const char *symbol, double points, const char *tipText, std::function<void(Button)> tap) {
            auto tile = wire(Pressable::create<Tile>(), std::move(tap));
            tile->icon()->setSymbol(symbol, points);
            tile->tip = tipText;
            return tile;
        };
        start = symbolTile("square.grid.2x2", 18, "시작", [this](Button b) { if (b == Button::Left) toggle(PanelId::StartMenu); });
        search = symbolTile("magnifyingglass", 17, "검색", [this](Button b) { if (b == Button::Left) toggle(PanelId::Launcher); });
        overview = symbolTile("rectangle.on.rectangle", 17, "작업 보기 (Win+Tab)", [this](Button b) {
            if (b == Button::Left) act(context.actions.openOverview, true);
        });
        more = symbolTile("ellipsis", 17, "앱 더 보기", [this](Button b) {
            if (b == Button::Left) act(context.actions.openOverview, true);
        });
        more->setHidden(true);
        divider = ui::plate(0, color::hairline());
        bar->contentView()->addSubview(divider);

        trayMore = wire(Pressable::create(8.0), [this](Button) { openTrayOverflow(); });
        trayMore->tip = "숨겨진 아이콘";
        trayMore->content()->addSubview(trayChevron);
        trayChevron->setTint(color::secondary());

        ime = wire(Pressable::create(8.0), [this](Button button) {
            if (button == Button::Left && context.services.system) {
                context.services.system->toggleIme();
            }
        });
        imePlate = ui::plate(7, color::subtle());
        imeLabel = ui::label("EN", 11, FontWeight::Bold, color::secondary());
        ime->content()->addSubview(imePlate);
        ime->content()->addSubview(imeLabel);

        status = wire(Pressable::create(11.0), [this](Button button) {
            if (button == Button::Left) {
                toggle(PanelId::ControlCenter);
            } else if (button == Button::Middle && context.services.system) {
                context.services.system->toggleMute();
            }
        });
        status->onScroll = [this](int steps) {
            if (context.services.system) {
                context.services.system->adjustVolume(steps * 0.04);
            }
        };
        volumeLabel = ui::label("", 11, FontWeight::Medium, color::secondary(), TextAlignment::Left);
        batteryLabel = ui::label("", 11, FontWeight::Medium, color::secondary(), TextAlignment::Left);
        for (const std::shared_ptr<View> &view : std::initializer_list<std::shared_ptr<View>>{wifiIcon, volumeIcon, volumeLabel, batteryIcon, batteryLabel}) {
            status->content()->addSubview(view);
        }

        clock = wire(Pressable::create(11.0), [this](Button button) {
            if (button == Button::Left) {
                toggle(PanelId::ControlCenter);
            }
        });
        clockTop = ui::label("", 12.5, FontWeight::Semibold, color::ink());
        clockBottom = ui::label("", 11, FontWeight::Medium, color::secondary());
        clock->content()->addSubview(clockTop);
        clock->content()->addSubview(clockBottom);

        desktop = wire(Pressable::create(3.0), [this](Button button) {
            if (button == Button::Left && context.services.hypr) {
                context.services.hypr->toggleShowDesktop();
            }
        });
        desktop->tip = "바탕 화면 보기 (Win+D)";
        sliverLine = ui::plate(0.5, color::pressed());
        desktop->content()->addSubview(sliverLine);
    }

    void connect() {
        auto &s = context.services;
        if (s.hypr) {
            connections.add(s.hypr->changed, [this] { syncSoon(DirtyHypr); });
        }
        if (s.apps) {
            const auto reload = [this] {
                icons.clear();
                lastAppGroups.clear();
                syncSoon(DirtyApps | DirtyTray);
            };
            connections.add(s.apps->changed, reload);
            connections.add(s.apps->iconThemeChanged, reload);
        }
        if (s.tray) {
            connections.add(s.tray->changed, [this] { syncSoon(DirtyTray); });
            connections.add(s.tray->menuChanged, [this](const std::string &key) {
                if (menu.isOpen() && menu.owner() == key) {
                    context.services.tray->fetchMenu(key, later.guard([this, key](bool ok, const MenuItem &tree) {
                        if (ok && menu.owner() == key) {
                            menu.update(tree);
                        }
                    }));
                }
            });
        }
        if (s.agent) {
            connections.add(s.agent->changed, [this] { syncSoon(DirtyAgent); });
        }
        if (s.system) {
            for (auto *signal : {&s.system->imeChanged, &s.system->audioChanged, &s.system->batteryChanged, &s.system->networkChanged}) {
                connections.add(*signal, [this] { syncSoon(DirtyStatus); });
            }
            connections.add(s.system->themeChanged, [this] { setAppearance(context.uiStyle()); });
            connections.add(s.system->prefsChanged, [this] { later.run([this] { prefsChanged(); }); });
        }
    }

    void setAppearance(UserInterfaceStyle style) {
        host->setAppearance(style);
        menu.setAppearance(style);
    }

    // ---- Surfaces ----

    wayland::LayerConfig barConfig() const {
        using namespace wayland;
        const uint32_t edge = geometry.edge == BarEdge::Bottom ? AnchorBottom : geometry.edge == BarEdge::Top ? AnchorTop
                              : geometry.edge == BarEdge::Left ? AnchorLeft : AnchorRight;
        const uint32_t along = rail() ? AnchorTop | AnchorBottom : AnchorLeft | AnchorRight;
        return {.nameSpace = "os-bar",
                .output = output,
                .layer = Layer::Top,
                .anchors = edge | along,
                .size = {geometry.surfaceWidth, geometry.surfaceHeight},
                .exclusiveZone = geometry.exclusiveZone,
                .margins = {},
                .keyboard = KeyboardInteractivity::None};
    }

    wayland::LayerConfig sensorConfig() const {
        using namespace wayland;
        const auto size = sensorGeometry(geometry.edge, outputSize);
        return {.nameSpace = "os-bar-sensor",
                .output = output,
                .layer = Layer::Overlay, // above a fullscreen window, whose edge still brings the bar
                .anchors = geometry.edge == BarEdge::Bottom ? AnchorBottom : geometry.edge == BarEdge::Top ? AnchorTop
                           : geometry.edge == BarEdge::Left ? AnchorLeft : AnchorRight,
                .size = {size.width, size.height},
                .exclusiveZone = -1,
                .margins = {},
                .keyboard = KeyboardInteractivity::None};
    }

    LinuxHost &ensureSensor() {
        if (!sensor) {
            sensorRoot = ui::RootView::create();
            sensorRoot->onPointerInside = [this](bool inside) {
                if (inside) {
                    extendGrace(kRevealGrace);
                    later.run([this] { evaluate(); });
                }
            };
            sensor = LinuxHost::createPanel(
                context.app, sensorConfig(), context.makeBackend(), [this] { return ui::controllerFor(sensorRoot); }
            );
            ui::enableHover(*sensor);
            sensor->setClosedHandler([this] { later.run([this] { outputLost(); }); });
        }
        return *sensor;
    }

    void applyGeometry() {
        const auto nextBar = barConfig();
        if (host->surface().layerConfig() != nextBar) {
            host->surface().setLayerConfig(nextBar);
        }
        if (sensor) {
            const auto nextSensor = sensorConfig();
            if (sensor->surface().layerConfig() != nextSensor) {
                sensor->surface().setLayerConfig(nextSensor);
            }
        }
        if (!lastInputRect || *lastInputRect != geometry.input) {
            lastInputRect = geometry.input;
            host->surface().setInputRegion(std::vector<wayland::Rect>{
                {geometry.input.x, geometry.input.y, geometry.input.width, geometry.input.height}});
        }
        reserve();
        View::performWithoutAnimation([this] {
            ui::place(*bar, geometry.bar);
            const auto rest = bar->center();
            const auto away = geometry.hiddenOffset();
            if (!shown) {
                bar->setCenter({rest.x + away.x, rest.y + away.y});
            }
            for (const auto &tile : apps) {
                tile->setEdge(geometry.edge);
            }
            for (const auto &tile : {start, search, overview, more}) {
                tile->setEdge(geometry.edge);
            }
        });
    }

    void reserve() {
        if (!context.services.hypr) {
            return;
        }
        const os_services::Insets next = enabled && !down ? geometry.reserved : os_services::Insets{};
        if (lastReserved && lastReserved->left == next.left && lastReserved->top == next.top &&
            lastReserved->right == next.right && lastReserved->bottom == next.bottom) {
            return;
        }
        lastReserved = next;
        context.services.hypr->setReserved(next);
    }

    void prefsChanged() {
        const auto next = readPrefs();
        const bool moved = next.edge != prefs.edge;
        if (!moved && next.autoHide == prefs.autoHide) {
            return;
        }
        prefs = next;
        hideTip();
        menu.close();
        const bool wasShown = shown;
        geometry = barGeometry(parseEdge(prefs.edge), prefs.autoHide, outputSize);
        if (moved && wasShown) {
            shown = false; // comes in anew from its new edge
        }
        applyGeometry();
        dirtyMask |= DirtyAll;
        if (moved) {
            extendGrace(2000ms);
        }
        if (shown) {
            sync();
        }
        evaluate();
    }

    void outputResized() {
        const auto size = ui::sizeOf(outputInfo());
        const auto surface = root->bounds().size;
        const bool rescaled = iconScale != 0 && iconScale != ui::displayScale();
        // The surface spans the output, whose own description may arrive later
        SizeD next = size;
        (rail() ? next.height : next.width) = rail() ? surface.height : surface.width;
        if (surface.width <= 0 || surface.height <= 0 || (next == outputSize && !rescaled)) {
            return;
        }
        outputSize = next;
        geometry = barGeometry(geometry.edge, prefs.autoHide, outputSize);
        applyGeometry();
        dirtyMask |= rescaled ? DirtyAll : DirtyLayout;
        sync();
    }

    void outputLost() {
        shown = false;
        dirtyMask |= DirtyAll;
        lastInputRect.reset();
        const auto outputs = context.app.outputs();
        if (outputs.empty()) {
            return; // the next change of Hyprland's tries again
        }
        const auto info = outputInfo();
        output = info.name;
        outputSize = ui::sizeOf(info);
        geometry = barGeometry(geometry.edge, prefs.autoHide, outputSize);
        applyGeometry();
        evaluate();
    }

    // ---- Coming and going ----

    void extendGrace(std::chrono::milliseconds duration) {
        // A reveal keeps its longer time when the pointer only brushes the bar
        const auto until = std::chrono::steady_clock::now() + duration;
        if (graceTimer.isActive() && until <= graceUntil) {
            return;
        }
        graceUntil = until;
        graceTimer.start(duration);
    }
    std::chrono::steady_clock::time_point graceUntil;

    bool pressed() const {
        const auto &views = bar->contentView()->subviews();
        return std::ranges::any_of(views, [](const std::shared_ptr<View> &view) {
            const auto *item = dynamic_cast<const Pressable *>(view.get());
            return item && item->isPressed();
        });
    }

    void evaluate() {
        if (down) {
            return;
        }
        const auto *hypr = context.services.hypr;
        VisibilityInputs in;
        in.enabled = enabled;
        in.autoHide = prefs.autoHide;
        in.workspaceHasWindows = hypr && hypr->workspaceHasWindows();
        in.popupOpen = !openPanels.empty() || menu.isOpen() || !wantedMenu.empty();
        in.pointerOnBar = pointerInside || pressed();
        in.grace = graceTimer.isActive();
        const bool show = barShouldShow(in);
        if (show != shown) {
            show ? reveal() : conceal();
        } else if (!show && !hideTimer.isActive()) {
            updateSensor();
        }
    }

    ipr::Point restCenter() const {
        return {geometry.bar.x + geometry.bar.width / 2, geometry.bar.y + geometry.bar.height / 2};
    }

    void reveal() {
        shown = true;
        hideTimer.stop();
        if (dirtyMask != DirtyNone) {
            sync();
        }
        refreshClock();
        host->show();
        if (sensor) {
            sensor->hide();
        }
        View::animateSpring(kSlideIn, 0.12, 0, 0, {}, [this] { bar->setCenter(restCenter()); });
    }

    void conceal() {
        shown = false;
        hideTip();
        const auto away = geometry.hiddenOffset();
        const auto rest = restCenter();
        View::animate(kSlideOut, 0, AnimationOptions(AnimationCurve::EaseIn), [&] {
            bar->setCenter({rest.x + away.x, rest.y + away.y});
        });
        hideTimer.start(std::chrono::milliseconds(int(kSlideOut * 1000) + 20));
    }

    void finishHide() {
        if (shown) {
            return;
        }
        host->hide();
        pointerInside = false;
        clockTimer.stop();
        updateSensor();
    }

    void updateSensor() {
        const bool wanted = enabled && !down && !shown;
        if (wanted) {
            auto &s = ensureSensor();
            if (!s.isShown()) {
                s.show();
            }
        } else if (sensor && sensor->isShown()) {
            sensor->hide();
        }
    }

    // ---- Clock ----

    void refreshClock() {
        const auto now = localNow();
        if (rail()) {
            char text[8];
            std::snprintf(text, sizeof(text), "%02d", now.tm_hour);
            ui::setText(*clockTop, text);
            std::snprintf(text, sizeof(text), "%02d", now.tm_min);
            ui::setText(*clockBottom, text);
        } else {
            ui::setText(*clockTop, clockTime(now));
            ui::setText(*clockBottom, clockDate(now));
        }
        static constexpr const char *days[] = {"일", "월", "화", "수", "목", "금", "토"};
        clock->tip = std::to_string(now.tm_year + 1900) + "년 " + std::to_string(now.tm_mon + 1) + "월 " +
                     std::to_string(now.tm_mday) + "일 (" + days[now.tm_wday] + ")";
        if (rail()) {
            clock->tip += " " + clockTime(now);
        }
        scheduleTick();
    }

    void scheduleTick() {
        if (!shown) {
            clockTimer.stop();
            return;
        }
        long nanoseconds = 0;
        const auto now = localNow(&nanoseconds);
        clockTimer.start(untilNextMinute(now, nanoseconds));
    }

    void tick() {
        const double before = clockLength();
        refreshClock();
        if (clockLength() != before) {
            layout(false);
        } else {
            layoutClock();
        }
    }

    double clockLength() const {
        return rail() ? 44 : std::max(ui::textWidth(*clockTop), ui::textWidth(*clockBottom)) + 20;
    }

    // ---- Content ----

    void syncSoon(uint32_t mask = DirtyAll) {
        dirtyMask |= mask;
        if (std::exchange(syncPosted, true)) {
            return;
        }
        later.run([this] {
            syncPosted = false;
            evaluate();
            if (shown && dirtyMask != DirtyNone) {
                sync();
            }
        });
    }

    std::shared_ptr<const uiui::Image> appIcon(const std::string &id) {
        if (const auto found = icons.find(id); found != icons.end()) {
            return found->second;
        }
        std::shared_ptr<const uiui::Image> image;
        if (auto *service = context.services.apps) {
            if (const auto *app = service->byId(id)) {
                // As many pixels as it covers, so nothing scales it afterwards
                image = ui::toImage(service->icon(*app, int(std::lround(kIcon * ui::displayScale()))), ui::displayScale());
            }
        }
        return icons[id] = image;
    }

    void sync() {
        uint32_t mask = std::exchange(dirtyMask, DirtyNone);
        if (iconScale != ui::displayScale()) {
            iconScale = ui::displayScale();
            icons.clear();
            lastAppGroups.clear();
            mask = DirtyAll;
        }
        bool needsLayout = (mask & DirtyLayout) != 0;
        if (mask & DirtyAgent) {
            needsLayout |= syncAgent();
        }
        if (mask & DirtyHypr) {
            needsLayout |= syncSpaces();
        }
        if (mask & (DirtyHypr | DirtyApps)) {
            needsLayout |= syncApps((mask & DirtyApps) != 0);
        }
        if (mask & DirtyTray) {
            needsLayout |= syncTray();
        }
        if (mask & DirtyStatus) {
            needsLayout |= syncStatus();
        }
        if (mask & DirtyClock) {
            const double before = clockLength();
            refreshClock();
            needsLayout |= clockLength() != before;
        }
        if (mask & DirtyPanels) {
            start->setEngaged(openPanels.contains(PanelId::StartMenu));
            search->setEngaged(openPanels.contains(PanelId::Launcher));
            overview->setEngaged(openPanels.contains(PanelId::Overview));
            agent->setEngaged(openPanels.contains(PanelId::QuickAgent) || openPanels.contains(PanelId::AgentHub));
            status->setEngaged(openPanels.contains(PanelId::ControlCenter));
        }
        if (needsLayout) {
            layout(true);
        }
    }

    bool syncAgent() {
        const double before = agentLength();
        const int running = context.services.agent ? context.services.agent->runningCount() : 0;
        agentIcon->setSymbol("sparkles", 15);
        agentIcon->setTint(running ? color::accent() : color::secondary());
        agentLabel->setTextColor(running ? color::ink() : color::secondary());
        agentLabel->setHidden(rail());
        agentBadge->setHidden(running == 0);
        ui::setText(*agentCount, running > 99 ? "99+" : std::to_string(running));
        agent->tip = running ? "에이전트 " + std::to_string(running) + "개 실행 중" : rail() ? "에이전트" : "";
        return agentLength() != before;
    }

    bool syncSpaces() {
        const auto *hypr = context.services.hypr;
        const int focused = hypr ? hypr->focusedWorkspace() : -1;
        const bool focusChanged = std::exchange(lastFocusedWorkspace, focused) != focused;
        for (size_t index = 0; index < spaces.size(); ++index) {
            const int id = int(index) + 1;
            const bool active = focused == id;
            const bool occupied = hypr && hypr->userWorkspaces()[index].windows > 0;
            spaces[index]->setState(active, occupied, rail());
        }
        return focusChanged;
    }

    void walkSpaces(int steps) {
        auto *hypr = context.services.hypr;
        if (!hypr) {
            return;
        }
        const int from = hypr->focusedWorkspace();
        const int next = from >= 1 && from <= os_services::kUserWorkspaces ? from + (steps > 0 ? -1 : 1) : 1;
        if (next >= 1 && next <= os_services::kUserWorkspaces) {
            hypr->focusWorkspace(next);
        }
    }

    bool syncApps(bool forceReload) {
        auto *service = context.services.apps;
        const auto *hypr = context.services.hypr;
        std::vector<AppRef> pins;
        if (service) {
            for (const auto *app : service->pinned(kPins)) {
                pins.push_back({app->id, app->name});
            }
        }
        static const std::vector<HyprWindow> kNoWindows;
        const auto *active = hypr ? hypr->activeWindow() : nullptr;
        auto groups = groupApps(
            pins, hypr ? hypr->windows() : kNoWindows, active ? active->address : "",
            [service](std::string_view name) -> std::optional<AppRef> {
                const auto *app = service ? service->forWindowClass(name) : nullptr;
                return app ? std::optional<AppRef>({app->id, app->name}) : std::nullopt;
            }
        );
        if (!forceReload && groups == lastAppGroups) {
            return false;
        }

        const auto updateTile = [this](Tile &tile, const AppGroup &group) {
            tile.group = group;
            const auto image = group.appId.empty() ? nullptr : appIcon(group.appId);
            if (image != tile.shownImage) {
                tile.shownImage = image;
                tile.icon()->setPicture(image);
            }
            tile.setMonogram(image ? "" : monogram(group.label));
            tile.setWindows(group.running(), group.focused(), group.urgent);
            tile.tip = group.windows.size() > 1 ? group.label + " · 창 " + std::to_string(group.windows.size()) + "개"
                       : group.running() && !group.title.empty() ? group.title
                                                                 : group.label;
        };

        bool orderChanged = groups.size() != apps.size();
        if (!orderChanged) {
            for (size_t i = 0; i < groups.size(); ++i) {
                if (apps[i]->key != groups[i].key) {
                    orderChanged = true;
                    break;
                }
            }
        }

        if (!orderChanged) {
            for (size_t i = 0; i < groups.size(); ++i) {
                if (forceReload || apps[i]->group != groups[i]) {
                    updateTile(*apps[i], groups[i]);
                }
            }
            lastAppGroups = std::move(groups);
            return false;
        }

        std::vector<std::shared_ptr<Tile>> next;
        next.reserve(groups.size());
        for (const AppGroup &group : groups) {
            const auto found = std::ranges::find(apps, group.key, [](const auto &tile) { return tile->key; });
            std::shared_ptr<Tile> tile;
            if (found != apps.end()) {
                tile = *found;
            } else {
                tile = Pressable::create<Tile>();
                tile->key = group.key;
                tile->setEdge(geometry.edge);
                auto *raw = tile.get();
                wire(tile, [this, raw](Button button) {
                    // The tile may have gone since the click
                    const auto still = std::ranges::find(apps, raw, [](const auto &t) { return t.get(); });
                    if (still != apps.end()) {
                        const auto kept = *still;
                        appTapped(*kept, button);
                    }
                });
            }
            updateTile(*tile, group);
            next.push_back(std::move(tile));
        }
        for (const auto &tile : apps) {
            if (std::ranges::find(next, tile) == next.end()) {
                tile->shownImage.reset();
                tile->icon()->setPicture(nullptr);
                tile->removeFromSuperview();
            }
        }
        apps = std::move(next);
        lastAppGroups = std::move(groups);

        // Evict cached icons for apps no longer pinned or running on the taskbar
        std::erase_if(icons, [this](const auto &entry) {
            return std::ranges::none_of(lastAppGroups, [&](const AppGroup &g) { return g.appId == entry.first; });
        });
        return true;
    }

    void appTapped(const Tile &tile, Button button) {
        auto *service = context.services.apps;
        auto *hypr = context.services.hypr;
        const AppGroup group = tile.group;
        const auto launch = [&] {
            const auto *app = service && !group.appId.empty() ? service->byId(group.appId) : nullptr;
            if (app) {
                service->launch(*app);
            }
        };
        if (button == Button::Middle) {
            launch();
            return;
        }
        if (button == Button::Right) {
            openAppMenu(tile);
            return;
        }
        static const std::vector<HyprWindow> kNoWindows;
        const auto click = clickApp(group, hypr ? hypr->windows() : kNoWindows);
        switch (click.kind) {
            case AppClick::Kind::Launch: launch(); break;
            case AppClick::Kind::Focus: hypr->focusWindow(click.window); break;
            case AppClick::Kind::Park: hypr->parkToBubble(click.window); break;
        }
    }

    bool syncTray() {
        const size_t prevCount = tray.size();
        const bool prevOverflow = !trayHidden.empty();
        auto *service = context.services.tray;
        std::vector<TrayView> next;
        size_t shownItems = 0;
        const size_t cap = rail() ? kRailTrayItems : kTrayItems;
        trayHidden.clear();
        if (service && context.services.apps) {
            for (const auto *item : service->items()) {
                if (item->status == "Passive") {
                    continue;
                }
                if (shownItems == cap) {
                    trayHidden.push_back(item->key);
                    continue;
                }
                ++shownItems;
                const auto found = std::ranges::find(tray, item->key, &TrayView::key);
                TrayView entry;
                if (found != tray.end()) {
                    entry = *found;
                } else {
                    entry.key = item->key;
                    entry.icon = IconView::create();
                    entry.view = wire(Pressable::create(8.0), [this, key = item->key](Button button) { trayTapped(key, button); });
                    entry.view->content()->addSubview(entry.icon);
                    entry.view->onScroll = [this, key = item->key](int steps) {
                        context.services.tray->scroll(key, steps * 120);
                    };
                }
                const auto picture = service->icon(item->key, int(std::lround(16 * ui::displayScale())), context.services.apps->icons());
                if (!entry.icon->hasImage() || !samePicture(picture, entry.picture)) {
                    entry.picture = picture;
                    if (auto image = ui::toGlyph(picture, ui::displayScale())) {
                        entry.icon->setPicture(image);
                    } else {
                        entry.icon->setSymbol("circle.fill", 8);
                    }
                }
                entry.view->tip = !item->tooltipTitle.empty() ? item->tooltipTitle : !item->title.empty() ? item->title : item->id;
                next.push_back(std::move(entry));
            }
        }
        bool orderChanged = next.size() != prevCount || (!trayHidden.empty()) != prevOverflow;
        if (!orderChanged) {
            for (size_t i = 0; i < next.size(); ++i) {
                if (tray[i].key != next[i].key) {
                    orderChanged = true;
                    break;
                }
            }
        }
        for (const auto &entry : tray) {
            if (std::ranges::find(next, entry.key, &TrayView::key) == next.end()) {
                entry.view->removeFromSuperview();
            }
        }
        tray = std::move(next);
        return orderChanged;
    }
    std::vector<std::string> trayHidden;

    bool syncStatus() {
        const double before = statusLength();
        const bool hadBattery = !batteryIcon->isHidden();
        const bool hadVolLabel = !volumeLabel->isHidden();
        const auto *system = context.services.system;
        const os_services::ImeState input = system ? system->ime() : os_services::ImeState{};
        const bool hangul = input.mode == "hangul";
        ui::setText(*imeLabel, hangul ? "한" : "EN");
        imeLabel->setTextColor(hangul ? color::onAccent() : color::secondary());
        if (!(imePlate->backgroundColor() == (hangul ? color::accent() : color::subtle()))) {
            imePlate->setBackgroundColor(hangul ? color::accent() : color::subtle());
        }
        ime->tip = hangul ? "한글 입력 · 클릭하여 전환" : "영문 입력 · 클릭하여 전환";

        const auto network = system ? system->network() : os_services::NetworkState{};
        const auto audio = system ? system->audio() : os_services::AudioState{};
        const auto battery = system ? system->battery() : os_services::BatteryState{};
        const bool online = network.wifiEnabled && !network.ssid.empty();
        wifiIcon->setSymbol(network.wifiEnabled ? "wifi" : "wifi.slash", 13);
        wifiIcon->setTint(online ? color::ink() : color::muted());
        const bool silent = audio.muted || audio.volume <= 0.001;
        volumeIcon->setSymbol(silent                ? "speaker.slash.fill"
                              : audio.volume < 0.34 ? "speaker.wave.1.fill"
                              : audio.volume < 0.67 ? "speaker.wave.2.fill"
                                                    : "speaker.wave.3.fill", 12);
        volumeIcon->setTint(silent ? color::muted() : color::ink());
        const std::string volume = std::to_string(std::lround(audio.volume * 100)) + "%";
        ui::setText(*volumeLabel, audio.muted ? "음소거" : volume);
        volumeLabel->setTextColor(silent ? color::muted() : color::secondary());
        volumeLabel->setHidden(rail() || !audio.available);

        const bool low = battery.available && !battery.charging() && !battery.onAcPower && battery.percent <= 20;
        batteryIcon->setHidden(!battery.available);
        batteryLabel->setHidden(!battery.available || rail());
        batteryIcon->setSymbol(battery.charging()       ? "battery.100.bolt"
                               : battery.percent > 87 ? "battery.100"
                               : battery.percent > 62 ? "battery.75"
                               : battery.percent > 37 ? "battery.50"
                               : battery.percent > 10 ? "battery.25"
                                                      : "battery.0", 14);
        batteryIcon->setTint(low ? color::red() : battery.charging() ? color::green() : color::ink());
        ui::setText(*batteryLabel, std::to_string(battery.percent) + "%");
        batteryLabel->setTextColor(low ? color::red() : color::secondary());

        std::string text = online ? network.ssid : network.wifiEnabled ? "연결 안 됨" : "Wi-Fi 꺼짐";
        if (audio.available) {
            text += audio.muted ? " · 음소거" : " · 음량 " + volume;
        }
        if (battery.available && rail()) {
            text += " · 배터리 " + std::to_string(battery.percent) + "%";
        }
        status->tip = text;
        return statusLength() != before || hadBattery != !batteryIcon->isHidden() || hadVolLabel != !volumeLabel->isHidden();
    }

    // ---- Layout ----

    // `along` the bar, across all of it: every point of the bar belongs to the nearest thing
    RectD slot(double along, double length) const {
        return rail() ? RectD{0, along, double(geometry.thickness), length} : RectD{along, 0, length, double(geometry.thickness)};
    }

    void layoutPill(Pressable &view, double along, double length) {
        const RectD frame = slot(along, length);
        ui::place(view, frame);
        view.setBackingFrame(ui::rect(centered({0, 0, frame.width, frame.height}, rail() ? kBacking : length, rail() ? length : kPill)));
    }

    double agentLength() const {
        if (rail()) {
            return 40;
        }
        const double badge = agentBadge->isHidden() ? 0 : badgeWidth() + 6;
        return ui::snapUp(12 + 17 + 6 + ui::textWidth(*agentLabel) + badge + 12);
    }
    double badgeWidth() const { return std::max(16.0, ui::textWidth(*agentCount) + 9); }

    void layoutAgent(double along) {
        layoutPill(*agent, along, agentLength());
        const double middle = geometry.thickness / 2.0;
        if (rail()) {
            const RectD area{0, 0, double(geometry.thickness), 40};
            ui::place(*agentIcon, centered(area, 20, 20));
            ui::place(*agentBadge, {middle + 4, 3, badgeWidth(), 16});
        } else {
            ui::place(*agentIcon, {12, ui::snap(middle - 9), 17, 18});
            ui::place(*agentLabel, {35, 0, ui::textWidth(*agentLabel), double(geometry.thickness)});
            ui::place(*agentBadge, {35 + ui::textWidth(*agentLabel) + 6, ui::snap(middle - 8), badgeWidth(), 16});
        }
        ui::place(*agentCount, {0, 0, badgeWidth(), 16});
    }

    double statusLength() const {
        if (rail()) {
            return batteryIcon->isHidden() ? 52 : 76;
        }
        double length = 11 + wifiIcon->imageWidth() + 9 + volumeIcon->imageWidth();
        if (!volumeLabel->isHidden()) {
            length += 4 + ui::textWidth(*volumeLabel);
        }
        if (!batteryIcon->isHidden()) {
            length += 9 + batteryIcon->imageWidth() + 4 + ui::textWidth(*batteryLabel);
        }
        return ui::snapUp(length + 11);
    }

    void layoutStatus(double along) {
        layoutPill(*status, along, statusLength());
        const double thickness = geometry.thickness;
        if (rail()) {
            double y = 2;
            for (const auto &icon : {wifiIcon, volumeIcon, batteryIcon}) {
                ui::place(*icon, {0, y, thickness, 24});
                y += 24;
            }
            return;
        }
        double x = 11;
        const auto put = [&](View &view, double width, double gap) {
            ui::place(view, {ui::snap(x), 0, width, thickness});
            x += width + gap;
        };
        put(*wifiIcon, wifiIcon->imageWidth(), 9);
        put(*volumeIcon, volumeIcon->imageWidth(), volumeLabel->isHidden() ? 9 : 4);
        if (!volumeLabel->isHidden()) {
            put(*volumeLabel, ui::textWidth(*volumeLabel), 9);
        }
        put(*batteryIcon, batteryIcon->imageWidth(), 4);
        put(*batteryLabel, ui::textWidth(*batteryLabel), 0);
    }

    void layoutClock() {
        const double thickness = geometry.thickness, middle = thickness / 2;
        const auto alignment = rail() ? TextAlignment::Center : TextAlignment::Right;
        if (clockTop->textAlignment() != alignment) {
            clockTop->setTextAlignment(alignment);
            clockBottom->setTextAlignment(alignment);
        }
        if (railClock != rail()) {
            railClock = rail();
            clockTop->setFont(Font::systemFont(rail() ? 14 : 12.5, FontWeight::Semibold));
            clockBottom->setFont(Font::systemFont(rail() ? 14 : 11, rail() ? FontWeight::Semibold : FontWeight::Medium));
        }
        if (rail()) {
            ui::place(*clockTop, {0, 5, thickness, 17});
            ui::place(*clockBottom, {0, 22, thickness, 17});
        } else {
            const double width = clockLength() - 20;
            ui::place(*clockTop, {10, ui::snap(middle - 16), width, 16});
            ui::place(*clockBottom, {10, ui::snap(middle), width, 15});
        }
    }
    std::optional<bool> railClock;

    void layout(bool animated) {
        layoutClock(); // sets the fonts its length depends on
        // What moves glides, what is new appears in place
        const bool glides = animated && shown && host && host->surface().isMapped();
        const auto change = [this] { layoutAll(); };
        glides ? void(View::animateSpring(0.32, 0.08, 0, 0, {}, change)) : View::performWithoutAnimation(change);
    }

    void layoutAll() {
        const double length = geometry.length();
        // Start
        double at = kPadding;
        layoutAgent(at);
        at += agentLength() + kPadding;
        double spacesLength = 6;
        for (const auto &space : spaces) {
            ui::place(*space, slot(at + spacesLength, space->extent()));
            spacesLength += space->extent();
        }
        spacesLength += 6;
        ui::place(*spacesPlate, rail() ? RectD{(geometry.thickness - 32) / 2.0, at, 32, spacesLength}
                                       : RectD{at, (geometry.thickness - 30) / 2.0, spacesLength, 30});
        const double startEnd = at + spacesLength;

        // End, from the outside in
        double end = length - kSliver - 7;
        ui::place(*desktop, slot(end, length - end));
        const RectD sliver = slot(0, kSliver);
        desktop->setBackingFrame(ui::rect(rail() ? centered({0, 0, sliver.width, kSliver}, 26, kSliver) : centered({0, 0, kSliver, sliver.height}, kSliver, 26)));
        ui::place(*sliverLine, rail() ? centered({0, 0, sliver.width, kSliver}, 20, 1) : centered({0, 0, kSliver, sliver.height}, 1, 20));
        end -= 2;
        const auto before = [&end](double size) { return end -= size; };
        layoutPill(*clock, before(clockLength()), clockLength());
        layoutStatus(before(statusLength()));
        const double imeLength = rail() ? 30 : 34;
        layoutPill(*ime, before(imeLength + 2), imeLength);
        ime->setHoverColor(color::clear());
        const RectD imeArea = rail() ? RectD{0, 0, double(geometry.thickness), imeLength} : RectD{0, 0, imeLength, double(geometry.thickness)};
        ui::place(*imePlate, centered(imeArea, 28, 22));
        ui::place(*imeLabel, centered(imeArea, 28, 22));
        end -= tray.empty() ? 0 : 2;
        for (auto entry = tray.rbegin(); entry != tray.rend(); ++entry) {
            const double along = before(kTraySlot);
            const RectD frame = slot(along, kTraySlot);
            const RectD area{0, 0, frame.width, frame.height};
            ui::place(*entry->view, frame);
            entry->view->setBackingFrame(ui::rect(centered(area, 28, 28)));
            ui::place(*entry->icon, centered(area, 16, 16));
        }
        trayMore->setHidden(trayHidden.empty());
        if (!trayHidden.empty()) {
            const RectD frame = slot(before(22), 22);
            ui::place(*trayMore, frame);
            trayMore->setBackingFrame(ui::rect(centered({0, 0, frame.width, frame.height}, rail() ? 28 : 20, rail() ? 20 : 28)));
            trayChevron->setSymbol(rail() ? (geometry.edge == BarEdge::Left ? "chevron.right" : "chevron.left") : "chevron.up", 11);
            ui::place(*trayChevron, {0, 0, frame.width, frame.height});
        }

        // Center: in the middle of the bar, or of what is left
        const double full = rail() ? kRailSlot : kSlot, minimum = rail() ? kRailSlotMinimum : kSlotMinimum;
        const double from = startEnd + kClusterGap, to = end - kClusterGap;
        const double fixed = 3 * full + (apps.empty() ? 0 : kDivider);
        const TileFit fit = fitTiles(std::max(0.0, to - from - fixed), apps.size(), full, minimum);
        const size_t places = fit.visible + (fit.overflow ? 1 : 0);
        const double coreLength = fixed + double(places) * fit.slot;
        double along = std::max(from, std::min((length - coreLength) / 2, to - coreLength));
        along = ui::snap(along);
        for (const auto &tile : {start, search, overview}) {
            ui::place(*tile, slot(along, full));
            along += full;
        }
        divider->setHidden(apps.empty());
        const double line = 1 / ui::displayScale();
        ui::place(*divider, rail() ? RectD{(geometry.thickness - 22) / 2.0, ui::snap(along + kDivider / 2), 22, line}
                                   : RectD{ui::snap(along + kDivider / 2), (geometry.thickness - 22) / 2.0, line, 22});
        along += kDivider;
        for (size_t index = 0; index < apps.size(); ++index) {
            const auto &tile = apps[index];
            const bool visible = index < fit.visible;
            const bool fresh = tile->isHidden() || tile->bounds().size.width == 0;
            tile->setHidden(!visible);
            if (visible) {
                const RectD frame = slot(along, fit.slot);
                fresh ? View::performWithoutAnimation([&] { ui::place(*tile, frame); }) : ui::place(*tile, frame);
                along += fit.slot;
            }
        }
        more->setHidden(!fit.overflow);
        if (fit.overflow) {
            ui::place(*more, slot(along, fit.slot));
        }
    }

    // ---- Tooltip ----

    void hovered(const std::shared_ptr<Pressable> &view, bool inside) {
        if (inside) {
            tipOwner = view;
            if (tipShownFor.lock()) {
                later.run([this] { updateTip(); });
            } else {
                tipTimer.start(kTipDelay);
            }
        } else if (tipOwner.lock() == view) {
            tipOwner.reset();
            tipTimer.start(kTipLinger);
        }
    }

    void hideTip() {
        tipTimer.stop();
        tipOwner.reset();
        updateTip();
    }

    void updateTip() {
        const auto view = tipOwner.lock();
        if (!view || view->tip.empty() || !shown || menu.isOpen() || !openPanels.empty()) {
            if (std::exchange(tipShownFor, {}).lock()) {
                View::animate(0.1, [this] { tipFade->setAlpha(0); });
            }
            return;
        }
        const bool fresh = !tipShownFor.lock();
        tipShownFor = view;
        ui::setText(*tipLabel, view->tip);
        const double room = rail() ? 240 : 360;
        const double width = std::min(room, ui::textWidth(*tipLabel) + 22), height = 28;
        const auto center = view->center();
        const RectD &b = geometry.bar;
        RectD frame{0, 0, width, height};
        constexpr double kGap = 7;
        if (rail()) {
            frame.x = geometry.edge == BarEdge::Left ? b.right() + kGap : b.x - kGap - width;
            frame.y = ui::snap(std::clamp(b.y + center.y - height / 2, b.y, b.bottom() - height));
        } else {
            frame.y = geometry.edge == BarEdge::Bottom ? b.y - kGap - height : b.bottom() + kGap;
            frame.x = ui::snap(std::clamp(b.x + center.x - width / 2, b.x, b.right() - width));
        }
        const auto change = [&] {
            ui::place(*tipFade, frame);
            ui::place(*tip, {0, 0, width, height});
            ui::place(*tipLabel, {11, 0, width - 22, height});
        };
        fresh ? View::performWithoutAnimation(change) : void(View::animate(0.14, change));
        View::animate(0.12, [this] { tipFade->setAlpha(1); });
    }

    // ---- Menus ----

    // On the output
    RectD anchorOf(const View &view) const {
        const auto center = view.center();
        const auto size = view.bounds().size;
        return {geometry.surfaceOrigin.x + geometry.bar.x + center.x - size.width / 2,
                geometry.surfaceOrigin.y + geometry.bar.y + center.y - size.height / 2, size.width, size.height};
    }

    void openMenu(std::string owner, const View &anchor, MenuItem tree, std::function<void(int)> pick, std::function<void(int)> level = {},
                  std::function<void()> closed = {}) {
        hideTip();
        menu.open({.owner = std::move(owner),
                   .output = output,
                   .edge = geometry.edge,
                   .anchor = anchorOf(anchor),
                   .root = std::move(tree),
                   .onPick = std::move(pick),
                   .onLevel = std::move(level),
                   .onClosed = [this, closed = std::move(closed)] {
                       extendGrace(kLeaveGrace);
                       if (closed) {
                           closed();
                       }
                   }});
    }

    static MenuItem menuItem(int id, std::string label) {
        MenuItem item;
        item.id = id;
        item.label = std::move(label);
        return item;
    }
    static MenuItem menuLine() {
        MenuItem item;
        item.separator = true;
        return item;
    }

    void openAppMenu(const Tile &tile) {
        enum { NewWindow = 1, Pin, Unpin, Park, Close, Action = 100 };
        const AppGroup group = tile.group;
        auto *service = context.services.apps;
        const auto *app = service && !group.appId.empty() ? service->byId(group.appId) : nullptr;
        MenuItem tree;
        std::vector<std::string> actions;
        if (app) {
            tree.children.push_back(menuItem(NewWindow, group.running() ? "새 창" : "열기"));
            for (const auto &action : app->actions) {
                if (actions.size() < 6 && action.id != "new-window") {
                    tree.children.push_back(menuItem(Action + int(actions.size()), action.name));
                    actions.push_back(action.id);
                }
            }
            tree.children.push_back(menuLine());
            tree.children.push_back(group.pinned ? menuItem(Unpin, "작업 표시줄에서 제거") : menuItem(Pin, "작업 표시줄에 고정"));
        }
        if (group.running()) {
            tree.children.push_back(menuLine());
            tree.children.push_back(menuItem(Park, "버블로 보관"));
            tree.children.push_back(menuItem(Close, group.windows.size() > 1 ? "모든 창 닫기" : "창 닫기"));
        }
        openMenu("app:" + group.key, tile, std::move(tree), [this, group, actions](int id) {
            auto *apps = context.services.apps;
            auto *hypr = context.services.hypr;
            const auto *app = apps && !group.appId.empty() ? apps->byId(group.appId) : nullptr;
            // The pins as shown: before the first change they are only suggestions
            const auto pins = [&] {
                std::vector<std::string> ids;
                for (const auto *pinned : apps->pinned(kPins)) {
                    ids.push_back(pinned->id);
                }
                return ids;
            };
            if (id >= Action && app && size_t(id - Action) < actions.size()) {
                apps->launchAction(*app, actions[size_t(id - Action)]);
            } else if (id == NewWindow && app) {
                apps->launch(*app);
            } else if (id == Pin && app) {
                auto ids = pins();
                if (ids.size() >= kPins) {
                    ids.pop_back();
                }
                ids.push_back(group.appId);
                apps->setPinnedIds(ids);
                syncSoon(DirtyApps);
            } else if (id == Unpin && app) {
                auto ids = pins();
                std::erase(ids, group.appId);
                apps->setPinnedIds(ids);
                syncSoon(DirtyApps);
            } else if (id == Park && hypr) {
                hypr->parkToBubble(group.focused() ? group.focusedWindow : group.primaryWindow);
            } else if (id == Close && hypr) {
                for (const auto &address : group.windows) {
                    hypr->closeWindow(address);
                }
            }
        });
    }

    const View *trayAnchor(const std::string &key) const {
        const auto found = std::ranges::find(tray, key, &TrayView::key);
        return found != tray.end() ? found->view.get() : trayMore.get();
    }

    void trayTapped(const std::string &key, Button button) {
        auto *service = context.services.tray;
        if (!service || !service->item(key)) {
            return;
        }
        const RectD anchor = anchorOf(*trayAnchor(key));
        const auto position = outputInfo().position;
        const int x = int(std::lround(position.x + anchor.x + anchor.width / 2)), y = int(std::lround(position.y + anchor.y + anchor.height / 2));
        if (button == Button::Right) {
            openTrayMenu(key);
        } else if (button == Button::Middle) {
            service->secondaryActivate(key, x, y);
        } else {
            service->activate(key, x, y, later.guard([this, key] { openTrayMenu(key); }));
        }
    }

    void openTrayMenu(const std::string &key) {
        auto *service = context.services.tray;
        const auto *item = service ? service->item(key) : nullptr;
        if (!item) {
            return;
        }
        if (item->menuPath.empty()) {
            const RectD anchor = anchorOf(*trayAnchor(key));
            const auto position = outputInfo().position;
            service->contextMenu(key, int(std::lround(position.x + anchor.x + anchor.width / 2)), int(std::lround(position.y + anchor.y)));
            return;
        }
        wantedMenu = key; // keeps the bar up until the app has answered
        service->fetchMenu(key, later.guard([this, key](bool ok, const MenuItem &tree) {
            if (wantedMenu != key) {
                return; // another one was asked for meanwhile
            }
            wantedMenu.clear();
            if (!ok || !shown) {
                extendGrace(kLeaveGrace);
                later.run([this] { evaluate(); });
                return;
            }
            later.run([this, key, tree] { showTrayMenu(key, tree); });
        }));
    }

    void showTrayMenu(const std::string &key, const MenuItem &tree) {
        auto *service = context.services.tray;
        openMenu(
            key, *trayAnchor(key), tree, [service, key](int id) { service->clickMenuItem(key, id); },
            [this, service, key](int id) {
                service->menuOpened(key, id);
                service->fetchMenu(key, later.guard([this, key, id](bool ok, const MenuItem &level) {
                    if (ok && menu.isOpen() && menu.owner() == key) {
                        menu.fill(id, level.children);
                    }
                }), id);
            },
            [service, key] { service->menuClosed(key); }
        );
        service->menuOpened(key);
    }

    void openTrayOverflow() {
        auto *service = context.services.tray;
        if (!service || !context.services.apps) {
            return;
        }
        MenuItem tree;
        const auto keys = trayHidden;
        for (size_t index = 0; index < keys.size(); ++index) {
            const auto *item = service->item(keys[index]);
            if (!item) {
                continue;
            }
            auto row = menuItem(int(index) + 1, !item->title.empty() ? item->title : item->id);
            row.icon = service->icon(item->key, int(std::lround(16 * ui::displayScale())), context.services.apps->icons());
            tree.children.push_back(std::move(row));
        }
        openMenu("tray", *trayMore, std::move(tree), [this, keys](int id) { trayTapped(keys[size_t(id - 1)], Button::Left); });
    }

    void shutdown() {
        if (std::exchange(down, true)) {
            return;
        }
        connections.clear();
        reserve();
        for (auto *timer : {&clockTimer, &graceTimer, &hideTimer, &tipTimer}) {
            timer->stop();
        }
        menu.closeNow();
        shown = false;
        host->hide();
        if (sensor) {
            sensor->hide();
        }
    }
};

TaskbarPanel::TaskbarPanel(ShellContext &context, std::string output)
    : impl_(std::make_unique<Impl>(context, std::move(output))) {}
TaskbarPanel::~TaskbarPanel() {
    shutdown();
}

void TaskbarPanel::setAppearance(bool lightMode) {
    impl_->setAppearance(lightMode ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
}
void TaskbarPanel::setVisible(bool visible) {
    if (std::exchange(impl_->enabled, visible) != visible) {
        impl_->reserve();
        impl_->evaluate();
        impl_->updateSensor();
    }
}
bool TaskbarPanel::isVisible() const {
    return impl_->shown;
}
void TaskbarPanel::shutdown() {
    impl_->shutdown();
}
void TaskbarPanel::setPanelOpen(PanelId panel, bool open) {
    if (open ? impl_->openPanels.insert(panel).second : impl_->openPanels.erase(panel) > 0) {
        if (!open) {
            impl_->extendGrace(kLeaveGrace);
        }
        impl_->syncSoon(Impl::DirtyPanels);
    }
}
void TaskbarPanel::peek(std::chrono::milliseconds duration) {
    impl_->extendGrace(duration);
    impl_->evaluate();
}
void TaskbarPanel::openTrayMenu(const std::string &key) {
    peek(1000ms);
    impl_->openTrayMenu(key);
}
void TaskbarPanel::closeMenus() {
    impl_->wantedMenu.clear();
    impl_->menu.close();
}
bool TaskbarPanel::isMenuOpen() const {
    return impl_->menu.isOpen();
}
const BarGeometry &TaskbarPanel::geometry() const {
    return impl_->geometry;
}
RectD TaskbarPanel::barFrame() const {
    const auto &g = impl_->geometry;
    return {g.surfaceOrigin.x + g.bar.x, g.surfaceOrigin.y + g.bar.y, g.bar.width, g.bar.height};
}
LinuxHost &TaskbarPanel::barHost() const {
    return *impl_->host;
}
LinuxHost &TaskbarPanel::sensorHost() const {
    return impl_->ensureSensor();
}
LinuxHost &TaskbarPanel::menuHost() const {
    return impl_->menu.overlay().host();
}

} // namespace os_shell::bar
