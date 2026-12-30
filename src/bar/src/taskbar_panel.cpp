#include "os_shell/bar/taskbar_panel.hpp"

#include "menu_popup.hpp"

#include "UiUi/Animation/Spring.h"
#include "UiUi/Animation/SpringState.h"
#include "UiUi/Views/LiquidLens/LiquidLensView.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <set>
#include <utility>

namespace os_shell::bar {
using namespace uiui;
using namespace std::chrono_literals;
using os_services::HyprWindow;
using os_services::MenuItem;

namespace {
using Click = ui::Button;
using dock::Glyph;
using dock::Word;
using Picture = std::shared_ptr<const Image>;
using Box = std::shared_ptr<View>;
constexpr size_t kPins = 8;
constexpr double kIcon = 24, kTrayIcon = 18, kSymbol = 16;
constexpr double kSideGap = 12; // between two groups
constexpr double kAction = 40, kNarrowest = 32, kSpace = 28, kPart = 8;
constexpr double kDotLine = 34, kDot = 4;
constexpr double kTipHeight = 36, kTipPad = 16, kTipWidth = 320;
constexpr double kSlideIn = .23, kSlideOut = .18;
constexpr auto kRevealGrace = 900ms, kLeaveGrace = 340ms, kUnlockGrace = 2600ms;
constexpr double kUnlockScale = .74, kUnlockGrow = .6, kUnlockWait = .05, kUnlockSweep = .06;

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

// The capsule of light a pointer carries within one group: flat while it hovers, UiUi's own liquid lens while it
// presses. It is lifted only for the time of the contact, so a still pointer never keeps the display clock running.
class Lens final : public View {
    public:
    static std::shared_ptr<Lens> create() {
        auto lens = std::make_shared<Lens>();
        lens->setUserInteractionEnabled(false);
        lens->setAlpha(0);
        lens->glass_ = std::make_shared<LiquidLensView>(LiquidLensStyle::Small);
        lens->glass_->setRestingBackgroundColor(dock::inkWash(0));
        lens->addSubview(lens->glass_);
        lens->glass_->setLiftedContainerView(lens);
        return lens;
    }

    void aim(RectD box, const Color &fill) {
        tint(fill);
        if (target_ == box) return;
        const bool slides = target_ && alpha() > 0;
        const auto spring = Spring::fromSettlingDuration(.16, 1);
        const std::array<double, 4> wanted{box.x + box.width / 2, box.y + box.height / 2, box.width, box.height};
        for (size_t i = 0; i < wanted.size(); ++i) {
            if (slides) state_[i].retarget(wanted[i], spring);
            else state_[i].snap(wanted[i]);
        }
        target_ = box;
        position();
        if (slides) setNeedsAnimationUpdate();
        else last_.reset();
        View::animate(.08, 0, AnimationOptions(AnimationCurve::EaseOut), [this] { setAlpha(1); });
    }
    void tint(const Color &fill) {
        if (glass_->restingBackgroundColor() != fill) glass_->setRestingBackgroundColor(fill);
    }
    void press(bool down) {
        if (down ? target_ && window() : glass_->isLifted()) glass_->setLifted(down);
    }
    void clear() {
        press(false);
        if (!target_) return;
        target_.reset();
        last_.reset();
        View::animate(.11, 0, AnimationOptions(AnimationCurve::EaseOut), [this] { setAlpha(0); });
    }

    protected:
    // The field is as large as its group at all times. What it covers beyond would cost the next group its glass.
    void layoutSubviews() override {
        View::layoutSubviews();
        const auto size = bounds().size;
        View::performWithoutAnimation([&] { glass_->setFrame({0, 0, size.width, size.height}); });
    }
    bool advanceAnimations(double timestamp) override {
        if (!target_) return false;
        // The first frame after a rest has no past to catch up with
        const double dt = last_ ? std::clamp(timestamp - *last_, 0., .05) : 0;
        last_ = timestamp;
        bool moving = false;
        for (auto &value : state_) moving |= value.advance(dt, SpringTolerance::pixel(traitCollection().displayScale));
        position();
        if (!moving) last_.reset();
        return moving;
    }

    private:
    void position() {
        const ipr::Size flat{state_[2].value(), state_[3].value()};
        glass_->setLensGeometry({state_[0].value(), state_[1].value()}, flat, {flat.width + 4, flat.height + 2});
    }
    std::shared_ptr<LiquidLensView> glass_;
    std::array<SpringState, 4> state_;
    std::optional<double> last_;
    std::optional<RectD> target_;
};

struct Strip {
    Box carrier = std::make_shared<View>();
    std::shared_ptr<VisualEffectView> glass = dock::crystal(kBarHeight / 2., GlassEffectStyle::Clear);
    std::shared_ptr<Lens> lens = Lens::create();
    RectD frame;

    void attach(const Box &stage) {
        stage->addSubview(carrier);
        carrier->addSubview(glass);
        glass->contentView()->addSubview(lens);
    }
    void add(const Box &view) const { glass->contentView()->addSubview(view); }

    void place(RectD box) {
        frame = box;
        carrier->setFrame(ui::rect(box));
        const ipr::Rect local{0, 0, box.width, box.height};
        glass->setFrame(local);
        glass->setContinuousCornerRadius(std::min(box.width, box.height) / 2.);
        lens->setFrame(local);
    }
};

// Scrolling is orthogonal to button tracking. A mouse notch is three 17.5 pt lines on LinuxHost.
// Trackpad deltas accumulate until they cross the same threshold.
class Wheel final : public PanGestureRecognizer {
    public:
    static void attach(const Box &view, std::function<void(int)> consume) {
        auto wheel = std::make_shared<Wheel>();
        wheel->consume_ = std::move(consume);
        wheel->setAllowedScrollTypesMask(ScrollTypeMask::All);
        wheel->setShouldReceive([](const PointerEvent &) { return false; });
        wheel->addTarget(wheel, &Wheel::scroll);
        view->addGestureRecognizer(wheel);
    }

    private:
    void scroll() {
        if (state() == GestureState::Cancelled || state() == GestureState::Failed) {
            consumed_ = 0;
            return;
        }
        const auto moved = translation();
        const double along = std::abs(moved.y) >= std::abs(moved.x) ? moved.y : moved.x;
        constexpr double notch = 52.5;
        const int steps = int(std::trunc((along - consumed_) / notch * 1.001));
        if (steps != 0) {
            consumed_ += steps * notch;
            consume_(steps);
        }
        if (state() == GestureState::Ended) consumed_ = 0;
    }
    std::function<void(int)> consume_;
    double consumed_ = 0;
};

struct Item {
    explicit Item(Strip *owner) : strip(owner), button(dock::ActionButton::create()) {}
    Strip *strip;
    std::shared_ptr<dock::ActionButton> button;
    std::shared_ptr<Glyph> glyph;
    std::shared_ptr<Word> word;
    RectD box, seat; // in the strip: what takes the pointer, and where a state shows in it
    std::string tip;
    Picture image;
    bool chosen = false, running = false;

    void show(Picture symbol, const Color &color = dock::ink()) {
        if (!glyph) button->add(glyph = Glyph::create());
        glyph->setImage(std::move(symbol));
        glyph->setColor(color);
    }
    void say(const std::string &text, double size = 14, FontWeight weight = FontWeight::Medium) {
        if (!word) button->add(word = Word::create(size, weight));
        word->setText(text);
    }
    // One state at a time. Nothing is laid over another fill.
    Color fill(bool hovered) const {
        const bool down = hovered && button->isHighlighted();
        if (chosen) return dock::pointWash(down ? dock::kChosenPress : hovered ? dock::kChosenHover : dock::kChosen);
        return dock::inkWash(down ? dock::kPress : hovered ? dock::kHover + (running ? .025f : 0) : running ? dock::kHover : 0);
    }
};

using Key = std::shared_ptr<Item>;
struct App {
    AppGroup group;
    Key item;
    Box dot;
    std::shared_ptr<Word> alarm;
};

struct Tray {
    std::string key;
    Key item;
    os_services::ImagePtr source;
};

MenuItem menuEntry(int id, const std::string &label) {
    MenuItem item;
    item.id = id;
    item.label = label;
    return item;
}

void divide(MenuItem &menu) {
    if (!menu.children.empty() && !menu.children.back().separator) {
        menu.children.emplace_back().separator = true;
    }
}
} // namespace

struct TaskbarPanel::Impl {
    Impl(ShellContext &shell, std::string wantedOutput)
        : context(shell), output(std::move(wantedOutput)), later(shell.app.loop()), menu(shell),
          clockTimer(shell.app.loop(), [this] { refreshClock(); }), graceTimer(shell.app.loop(), [this] { evaluate(); }),
          hideTimer(shell.app.loop(), [this] { finishHide(); }), tipTimer(shell.app.loop(), [this] { updateTip(); }) {
        const auto info = outputInfo();
        output = info.name;
        outputSize = ui::sizeOf(info);
        prefs = readPrefs();
        geometry = barGeometry(parseEdge(prefs.edge), prefs.autoHide, outputSize);
        build();
        host = LinuxHost::createPanel(context.app, barConfig(), context.makeBackend(), [this] { return ui::controllerFor(root); });
        ui::enableHover(*host);
        host->setAppearance(context.uiStyle());
        host->setAdaptiveAppearance(true);
        for (auto *strip : strips()) host->setGlassProfile(strip->glass, wayland::GlassProfile::Clear);
        host->setGlassProfile(tip, wayland::GlassProfile::Clear);
        host->setClosedHandler([this] { later.run([this] { outputLost(); }); });
        applyGeometry();
        connect();
        sync();
        evaluate();
    }

    ShellContext &context;
    std::string output;
    ui::Later later;
    SizeD outputSize;
    os_services::BarPrefs prefs;
    BarGeometry geometry;

    std::shared_ptr<ui::RootView> root = ui::RootView::create(), sensorRoot;
    Box stage = std::make_shared<View>();
    Strip navigation, tasks, system;
    Key start, overview, search, agent, more, trayMore, ime, status, clock, desktop;
    std::array<Key, os_services::kUserWorkspaces> spaces;
    std::shared_ptr<Glyph> wifi = Glyph::create(), speaker = Glyph::create(), battery = Glyph::create();
    std::shared_ptr<Word> percent = Word::create(13, FontWeight::Semibold, dock::danger(), TextAlignment::Left, true);
    std::shared_ptr<Word> noon = Word::create(13, FontWeight::Medium);
    std::shared_ptr<Word> hour = Word::create(14, FontWeight::Semibold, dock::ink(), TextAlignment::Right, true);
    bool hasBattery = false, lowBattery = false;
    int agents = -1;
    std::vector<App> apps;
    std::vector<Tray> tray;
    std::vector<std::string> trayHidden;
    std::vector<AppGroup> lastAppGroups;
    std::map<std::string, Picture> icons;
    double iconScale = 0;
    int workspace = -1;
    std::optional<RectD> lastInputRect;
    std::optional<os_services::Insets> lastReserved;

    Box tipHolder = std::make_shared<View>();
    std::shared_ptr<VisualEffectView> tip = dock::crystal(kTipHeight / 2, GlassEffectStyle::Clear);
    std::shared_ptr<Word> tipWord = Word::create(14, FontWeight::Medium);
    std::weak_ptr<Item> hovered, menuAnchor;
    std::chrono::steady_clock::time_point warmUntil{};

    enum Dirty : uint32_t {
        DirtyNone = 0, DirtyHypr = 1, DirtyApps = 2, DirtyTray = 4, DirtyAgent = 8, DirtyStatus = 16,
        DirtyPanels = 32, DirtyLayout = 64, DirtyAll = 127
    };
    bool enabled = true, pointerInside = false, shown = false, syncPosted = false, down = false;
    uint32_t dirtyMask = DirtyAll;
    std::set<PanelId> openPanels;
    std::unique_ptr<LinuxHost> host, sensor;
    MenuPopup menu;
    std::string wantedMenu;
    wayland::Timer clockTimer, graceTimer, hideTimer, tipTimer;
    ui::Connections connections;

    std::array<Strip *, 3> strips() { return {&navigation, &tasks, &system}; }
    wayland::OutputInfo outputInfo() const { return ui::outputInfo(context.app, output); }
    os_services::BarPrefs readPrefs() const {
        return context.services.system ? context.services.system->barPrefs() : os_services::BarPrefs{};
    }
    bool rail() const { return geometry.vertical; }
    bool narrow() const { return geometry.length() < 860; } // apps before spaces
    bool tight() const { return rail() || geometry.length() < 900; } // the tray folds

    template <typename Action, typename... Args> static void act(const Action &action, Args &&...args) {
        if (action) action(std::forward<Args>(args)...);
    }

    void toggle(PanelId panel) { act(context.actions.togglePanel, panel); }

    Key make(Strip *strip, std::string tipText, std::function<void(Click)> action) {
        auto item = std::make_shared<Item>(strip);
        item->tip = std::move(tipText);
        const std::weak_ptr<Item> weak = item;
        auto &button = item->button;
        button->onHover = [this, weak](bool inside) {
            if (const auto key = weak.lock()) hover(key, inside);
        };
        button->onPress = [this, weak](bool down) {
            const auto key = weak.lock();
            if (!key) return;
            if (down) hideTip();
            if (key->strip) key->strip->lens->press(down);
            paint(key);
        };
        button->addAction([this](const auto &) {
            later.run([this] { evaluate(); });
        }, ControlEvent::TouchUpOutside | ControlEvent::TouchCancel);
        button->setAction([this, weak, action = std::move(action)](const auto &) {
            const auto key = weak.lock();
            if (!key) return;
            later.run([this, key, button = key->button->mouseButton, action] {
                if (down || !key->button->window()) return;
                hideTip();
                action(button);
                evaluate();
            });
        });
        if (strip) strip->add(button);
        else root->addSubview(button);
        return item;
    }

    // The pointer's lens takes over the fill of the thing it is on
    void paint(const Key &key) {
        const bool on = key->strip && hovered.lock() == key;
        if (on) key->strip->lens->tint(key->fill(true));
        key->button->paint(on ? dock::inkWash(0) : key->fill(false), on ? .08 : .11);
    }

    void build() {
        root->addSubview(stage);
        for (auto *strip : strips()) strip->attach(stage);
        root->reach = [this](ipr::Point at) { return reach(at); };
        root->onBackgroundTap = [this](Click, PointD) {
            if (!openPanels.empty()) later.run([this] { act(context.actions.closeAllPopups); });
        };
        root->onPointerInside = [this](bool inside) {
            pointerInside = inside;
            if (inside) refreshClock();
            else if (prefs.autoHide) extendGrace(kLeaveGrace);
            later.run([this] { evaluate(); });
        };
        root->onLayout = [this] { later.run([this] { outputResized(); }); };

        buildNavigation();
        more = make(&tasks, "모든 창 보기", [this](Click click) {
            if (click == Click::Left) act(context.actions.openOverview, true);
        });
        buildSystem();

        desktop = make(nullptr, "바탕 화면 보기", [this](Click click) {
            if (click == Click::Left && context.services.hypr) context.services.hypr->toggleShowDesktop();
        });

        tipHolder->setHidden(true);
        tipHolder->setUserInteractionEnabled(false);
        root->addSubview(tipHolder);
        tipHolder->addSubview(tip);
        tip->contentView()->addSubview(tipWord);
    }

    void buildNavigation() {
        const auto panel = [this](std::string name, PanelId id) {
            return make(&navigation, std::move(name), [this, id](Click click) { if (click == Click::Left) toggle(id); });
        };
        start = panel("시작", PanelId::StartMenu);
        start->say("시작");
        overview = make(&navigation, "열린 창", [this](Click click) {
            if (click == Click::Left) act(context.actions.openOverview, true);
        });
        search = panel("검색", PanelId::Launcher);
        agent = make(&navigation, "에이전트", [this](Click click) {
            if (click == Click::Right) act(context.actions.openAgentHub, std::string());
            else if (click == Click::Left) act(context.actions.openQuickAgent, std::string());
        });
        for (size_t i = 0; i < spaces.size(); ++i) {
            const int id = int(i) + 1;
            spaces[i] = make(&navigation, "공간 " + std::to_string(id), [this, id](Click click) {
                if (auto *hypr = context.services.hypr; click == Click::Left && hypr) hypr->focusWorkspace(id);
            });
            spaces[i]->say(std::to_string(id));
        }
        Wheel::attach(navigation.carrier, [this](int steps) { later.run([this, steps] { walkSpaces(steps); }); });
    }

    void buildSystem() {
        trayMore = make(&system, "숨겨진 아이콘", [this](Click) { openTrayOverflow(); });
        ime = make(&system, "", [this](Click click) {
            if (click == Click::Left && context.services.system) context.services.system->toggleIme();
        });
        const auto control = [this](Click click) {
            if (click == Click::Left) toggle(PanelId::ControlCenter);
            else if (click == Click::Middle && context.services.system) context.services.system->toggleMute();
        };
        status = make(&system, "", control);
        for (const Box &view : std::initializer_list<Box>{wifi, speaker, battery, percent}) status->button->add(view);
        clock = make(&system, "", control);
        for (const Box &view : std::initializer_list<Box>{noon, hour}) clock->button->add(view);
        for (auto &key : {clock, status}) {
            Wheel::attach(key->button, [this](int steps) {
                if (context.services.system) context.services.system->adjustVolume(steps * .04);
            });
        }
    }

    void configure() {
        overview->show(ui::symbol("rectangle.on.rectangle", kSymbol));
        search->show(ui::symbol("magnifyingglass", kSymbol));
        more->show(ui::symbol("ellipsis", kSymbol));
        trayMore->show(ui::symbol(geometry.edge == BarEdge::Top ? "chevron.down" : geometry.edge == BarEdge::Left ? "chevron.right" :
                                  geometry.edge == BarEdge::Right ? "chevron.left" : "chevron.up", 13));
        agents = -1;
        refreshAgent();
    }

    void refreshAgent() {
        const int now = context.services.agent ? context.services.agent->runningCount() : 0;
        if (std::exchange(agents, now) == now) return;
        agent->tip = now > 0 ? "에이전트 " + std::to_string(now) + "개 실행 중" : "에이전트";
        // At work it is another shape, not only another color
        agent->show(ui::symbol(now ? "message.fill" : "message", kSymbol), now ? dock::point() : dock::ink());
    }

    void connect() {
        auto &s = context.services;
        if (s.hypr) {
            connections.add(s.hypr->changed, [this] { syncSoon(DirtyHypr); });
        }
        if (s.apps) {
            const auto reload = [this] {
                icons.clear();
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
        const auto config = barConfig();
        if (host->surface().layerConfig() != config) host->surface().setLayerConfig(config);
        if (sensor && sensor->surface().layerConfig() != sensorConfig()) sensor->surface().setLayerConfig(sensorConfig());
        const auto &input = geometry.input;
        if (lastInputRect != input) {
            lastInputRect = input;
            host->surface().setInputRegion(std::vector<wayland::Rect>{{input.x, input.y, input.width, input.height}});
        }
        reserve();
        View::performWithoutAnimation([&] {
            const auto &bar = geometry.bar;
            stage->setBounds({0, 0, bar.width, bar.height});
            const auto away = shown ? PointD{} : geometry.hiddenOffset();
            const auto rest = restCenter();
            stage->setCenter({rest.x + away.x, rest.y + away.y});
            desktop->box = rail() ? RectD{input.x, bar.bottom(), input.width, kEndMargin}
                                  : RectD{bar.right(), input.y, kEndMargin, input.height};
            desktop->button->setFrame(ui::rect(desktop->box));
        });
    }

    // Both the gap at the physical edge and the optical bezel are part of the nearest target.
    ipr::Point reach(ipr::Point point) const {
        const auto &bar = geometry.bar;
        const double along = rail() ? point.y - bar.y : point.x - bar.x;
        if (along < 0 || along >= geometry.length()) return point;
        const double across = rail() ? bar.x : bar.y;
        auto &cross = rail() ? point.x : point.y;
        cross = std::clamp(cross, across + 6, across + geometry.thickness - 6);
        return point;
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
        dirtyMask |= rescaled ? DirtyAll : DirtyLayout | DirtyTray;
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
        if (desktop->button->isTracking()) return true;
        for (const auto *strip : {&navigation, &tasks, &system}) {
            for (const auto &view : strip->glass->contentView()->subviews()) {
                if (auto *item = dynamic_cast<const Button *>(view.get()); item && item->isTracking()) return true;
            }
        }
        return false;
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
        ui::easeOut(kSlideIn, [this] { stage->setCenter(restCenter()); });
    }

    void conceal() {
        shown = false;
        hideTip();
        const auto away = geometry.hiddenOffset();
        const auto rest = restCenter();
        ui::easeOut(kSlideOut, [&] {
            stage->setCenter({rest.x + away.x, rest.y + away.y});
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

    void sync() {
        auto changes = std::exchange(dirtyMask, DirtyNone);
        if (iconScale != ui::displayScale()) {
            iconScale = ui::displayScale();
            icons.clear();
            changes = DirtyAll;
        }
        bool layout = changes & DirtyLayout;
        if (layout) {
            configure();
            refreshClock();
        } else if (changes & DirtyAgent) {
            refreshAgent();
        }
        if (changes & DirtyHypr) syncSpaces();
        if (changes & (DirtyApps | DirtyHypr)) layout |= syncApps(changes & DirtyApps);
        if (changes & DirtyTray) layout |= syncTray();
        if (changes & (DirtyLayout | DirtyStatus)) layout |= refreshStatus();
        if (layout) layoutAll();
        if (layout || (changes & (DirtyPanels | DirtyHypr | DirtyApps))) choose();
        if (!openPanels.empty() || menu.isOpen()) hideTip();
        else if (!tipHolder->isHidden()) updateTip();
    }

    void refreshClock() {
        long ns = 0;
        const auto now = localNow(&ns);
        const auto time = bar::clockTime(now); // "오후 3:07"
        const auto space = rail() ? time.find(' ') : std::string::npos;
        noon->setText(space == std::string::npos ? "" : time.substr(0, space));
        hour->setText(space == std::string::npos ? time : time.substr(space + 1));
        clock->tip = bar::clockDate(now) + "  " + bar::clockTime(now);
        if (shown) clockTimer.start(untilNextMinute(now, ns));
        else clockTimer.stop();
        if (hovered.lock() == clock && !tipHolder->isHidden()) updateTip();
    }

    bool refreshStatus() {
        const auto *service = context.services.system;
        const bool hangul = service && service->ime().mode == "hangul";
        const auto net = service ? service->network() : os_services::NetworkState{};
        const auto audio = service ? service->audio() : os_services::AudioState{};
        const auto power = service ? service->battery() : os_services::BatteryState{};
        ime->say(hangul ? "한" : "A", 14, FontWeight::Semibold);
        ime->tip = hangul ? "한글 입력 · 영문으로 전환" : "영문 입력 · 한글로 전환";
        const bool silent = audio.muted || audio.volume <= .001;
        wifi->setImage(ui::symbol(net.wifiEnabled ? "wifi" : "wifi.slash", kSymbol));
        speaker->setImage(ui::symbol(silent ? "speaker.slash.fill" : audio.volume < .34 ? "speaker.wave.1.fill" :
                                      audio.volume < .67 ? "speaker.wave.2.fill" : "speaker.wave.3.fill", kSymbol));
        const bool low = power.available && !power.charging() && !power.onAcPower && power.percent <= 20;
        battery->setImage(ui::symbol(power.charging() ? "battery.100.bolt" : power.percent > 87 ? "battery.100" :
                                      power.percent > 62 ? "battery.75" : power.percent > 37 ? "battery.50" :
                                      power.percent > 10 ? "battery.25" : "battery.0", kSymbol));
        battery->setColor(low ? dock::danger() : dock::ink());
        battery->setHidden(!power.available);
        // The number is worth its room only when it asks for something. Otherwise the tip has it.
        percent->setHidden(!low || rail());
        const auto percentText = std::to_string(power.percent) + "%";
        percent->setText(percentText);
        status->tip = !net.wifiEnabled ? "Wi-Fi 꺼짐" : net.ssid.empty() ? "연결 안 됨" : net.ssid;
        if (audio.available) status->tip += audio.muted ? " · 음소거" : " · 음량 " + std::to_string(std::lround(audio.volume * 100)) + "%";
        if (power.available) status->tip += " · 배터리 " + percentText;
        const bool changed = std::exchange(hasBattery, power.available) != power.available;
        return (std::exchange(lowBattery, low) != low) || changed;
    }

    void syncSpaces() {
        auto *hypr = context.services.hypr;
        workspace = hypr ? hypr->focusedWorkspace() : -1;
        for (size_t i = 0; i < spaces.size(); ++i) {
            const auto count = hypr ? hypr->userWorkspaces()[i].windows : 0;
            const bool here = workspace == int(i) + 1;
            spaces[i]->word->setWeight(here ? FontWeight::Semibold : FontWeight::Medium);
            spaces[i]->word->setColor(here ? dock::point() : count ? dock::ink() : dock::sub());
            spaces[i]->tip = "공간 " + std::to_string(i + 1) + (count ? " · 창 " + std::to_string(count) + "개" : "");
        }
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

    Picture icon(const std::string &appId) {
        if (appId.empty() || !context.services.apps) return {};
        if (const auto found = icons.find(appId); found != icons.end()) return found->second;
        auto &result = icons[appId];
        auto &service = *context.services.apps;
        if (const auto *entry = service.byId(appId)) {
            const auto source = service.icon(*entry, int(std::lround(kIcon * iconScale)));
            if (source) result = ui::toImage(source, double(std::max(source->width, source->height)) / kIcon);
        }
        return result;
    }

    void remove(const Key &item) {
        if (auto owner = hovered.lock(); owner == item) hover(owner, false);
        if (menuAnchor.lock() == item) menu.close();
        item->button->onHover = {};
        item->button->removeFromSuperview();
    }

    // The bar shows no names, so the full stop of this system's lists stands below the picture of the app in use
    void mark(const App &app) {
        const auto size = app.item->button->bounds().size;
        const bool here = app.group.focused();
        const double middle = size.width / 2, raise = here ? 1 : 0;
        const auto &picture = app.item->image ? Box(app.item->glyph) : Box(app.item->word);
        View::performWithoutAnimation([&] {
            if (picture) picture->setFrame({0, -raise, size.width, size.height});
            app.dot->setHidden(!here);
            const double ring = kDot / 2 + 1 / ui::displayScale();
            app.dot->setFrame({ui::snap(middle - ring), kDotLine - ring + (size.height - kBarHeight) / 2, 2 * ring, 2 * ring});
            app.alarm->setHidden(!app.group.urgent);
            app.alarm->setFrame({middle + 7, 1, 12, 18});
        });
        app.item->running = app.group.running();
    }

    bool syncApps(bool reload) {
        auto *service = context.services.apps;
        const auto *hypr = context.services.hypr;
        std::vector<AppRef> pins;
        if (service) {
            for (const auto *app : service->pinned(kPins)) pins.push_back({app->id, app->name});
        }
        static const std::vector<HyprWindow> noWindows;
        const auto *active = hypr ? hypr->activeWindow() : nullptr;
        auto groups = groupApps(pins, hypr ? hypr->windows() : noWindows, active ? active->address : "",
            [service](std::string_view name) -> std::optional<AppRef> {
                const auto *app = service ? service->forWindowClass(name) : nullptr;
                return app ? std::optional<AppRef>({app->id, app->name}) : std::nullopt;
            });
        if (!reload && groups == lastAppGroups) return false;
        const bool changed = !std::ranges::equal(groups, apps, {}, &AppGroup::key, [](const App &app) { return app.group.key; });
        std::vector<App> next;
        next.reserve(groups.size());
        for (const auto &group : groups) {
            auto found = std::ranges::find(apps, group.key, [](const App &app) { return app.group.key; });
            App app;
            if (found != apps.end()) {
                app = std::move(*found);
            } else {
                app.item = make(&tasks, "", [this, id = group.key](Click click) {
                    auto it = std::ranges::find(apps, id, [](const App &entry) { return entry.group.key; });
                    if (it != apps.end()) appTapped(*it, click);
                });
            }
            const auto image = icon(group.appId);
            auto &key = app.item;
            if (image != key->image || group.label != app.group.label || reload) {
                key->image = image;
                if (image) key->show(image);
                else key->say(monogram(group.label), 18, FontWeight::Semibold);
                if (key->glyph) key->glyph->setHidden(!image);
                if (key->word) key->word->setHidden(bool(image));
            }
            if (!app.dot) {
                const double ring = kDot / 2 + 1 / ui::displayScale();
                app.dot = dock::plate(dock::support(), ring);
                const auto core = dock::plate(dock::point(), kDot / 2);
                core->setFrame({1 / ui::displayScale(), 1 / ui::displayScale(), kDot, kDot});
                app.dot->addSubview(core);
                key->button->add(app.dot);
                app.alarm = Word::create(16, FontWeight::Semibold, dock::danger());
                app.alarm->setText("!");
                key->button->add(app.alarm);
            }
            key->tip = group.label;
            if (group.windows.size() > 1) key->tip += " · 창 " + std::to_string(group.windows.size()) + "개";
            else if (!group.title.empty() && group.title != group.label) key->tip += " · " + group.title;
            if (group.urgent) key->tip += " · 확인이 필요해요";
            app.group = group;
            if (!changed) mark(app);
            next.push_back(std::move(app));
        }
        for (const auto &old : apps) {
            if (old.item) remove(old.item);
        }
        apps = std::move(next);
        lastAppGroups = std::move(groups);
        return changed;
    }

    void appTapped(const App &entry, Click click) {
        const auto &group = entry.group;
        if (click == Click::Right) return openAppMenu(entry);
        static const std::vector<HyprWindow> noWindows;
        auto *hypr = context.services.hypr;
        const auto action = click == Click::Middle ? AppClick{} : clickApp(group, hypr ? hypr->windows() : noWindows);
        auto *service = context.services.apps;
        if (action.kind == AppClick::Kind::Launch && service && !group.appId.empty()) {
            if (const auto *app = service->byId(group.appId)) service->launch(*app);
        } else if (action.kind == AppClick::Kind::Focus && hypr) {
            hypr->focusWindow(action.window);
        } else if (action.kind == AppClick::Kind::Park && hypr) {
            hypr->parkToBubble(action.window);
        }
    }

    bool syncTray() {
        auto *service = context.services.tray;
        const auto items = service ? service->items() : std::vector<const os_services::TrayItem *>{};
        const auto present = std::ranges::count_if(items, [](const auto *item) { return item->status != "Passive"; });
        const size_t limit = tight() ? (present > 1 ? 0 : 1) : 4;
        bool changed = false;
        const bool hadMore = !trayHidden.empty();
        trayHidden.clear();
        std::vector<Tray> next;
        if (service) {
            for (const auto *item : items) {
                if (item->status == "Passive") continue;
                if (next.size() == limit) {
                    trayHidden.push_back(item->key);
                    continue;
                }
                Tray entry;
                const auto it = std::ranges::find(tray, item->key, &Tray::key);
                if (it != tray.end()) {
                    changed |= size_t(it - tray.begin()) != next.size();
                    entry = std::move(*it);
                } else {
                    entry.key = item->key;
                    entry.item = make(&system, "", [this, key = item->key](Click click) { trayTapped(key, click); });
                    Wheel::attach(entry.item->button, [service, key = item->key](int steps) { service->scroll(key, steps * 120); });
                }
                const auto source = context.services.apps ? service->icon(item->key, int(std::lround(kTrayIcon * iconScale)),
                                                                          context.services.apps->icons()) : nullptr;
                if (!samePicture(entry.source, source) || !entry.item->image) {
                    entry.source = source;
                    entry.item->image = source ? ui::toGlyph(source, double(std::max(source->width, source->height)) / kTrayIcon) : nullptr;
                    if (!entry.item->image) entry.item->image = ui::symbol("square.grid.2x2", kSymbol);
                    entry.item->show(entry.item->image);
                }
                entry.item->tip = !item->tooltipTitle.empty() ? item->tooltipTitle : !item->title.empty() ? item->title : item->id;
                next.push_back(std::move(entry));
            }
        }
        changed |= tray.size() != next.size() || hadMore != !trayHidden.empty();
        for (const auto &old : tray) {
            if (old.item) {
                remove(old.item);
                changed = true;
            }
        }
        tray = std::move(next);
        return changed;
    }

    // Every group uses the same along/across coordinates. The buttons tile the whole of it; a state shows 4 inside.
    void place(const Key &item, double along, double length, double around = 4) {
        const double depth = geometry.thickness;
        const auto turn = [this](double at, double across, double wide, double deep) {
            return rail() ? RectD{across, at, deep, wide} : RectD{at, across, wide, deep};
        };
        item->box = turn(along, 0, length, depth);
        const RectD seat = turn(2, around, length - 4, depth - 2 * around);
        item->seat = {item->box.x + seat.x, item->box.y + seat.y, seat.width, seat.height};
        item->button->setFrame(ui::rect(item->box));
        item->button->seat(ui::rect(seat), std::min(seat.width, seat.height) / 2);
        item->button->reach = rail() ? EdgeInsets{0, kEdgeMargin, 0, kEdgeMargin} : EdgeInsets{kEdgeMargin, 0, kEdgeMargin, 0};
        const ipr::Rect whole{0, 0, item->box.width, item->box.height};
        if (item->glyph) item->glyph->setFrame(whole);
        if (item->word) item->word->setFrame(whole);
    }
    void group(Strip &strip, double along, double length) const {
        const double depth = geometry.thickness;
        strip.place(rail() ? RectD{0, along, depth, length} : RectD{along, 0, length, depth});
    }

    double layoutNavigation() {
        double at = 2;
        const auto put = [&](const Key &key, double length) {
            place(key, at, length);
            at += length;
        };
        put(start, rail() ? 44 : 56);
        for (const auto &key : {overview, search, agent}) put(key, rail() ? 38 : kAction);
        if (!narrow()) at += kPart;
        for (const auto &key : spaces) {
            key->button->setHidden(narrow());
            if (!narrow()) put(key, rail() ? 26 : kSpace);
        }
        const double extent = at + (rail() ? 6 : 4);
        group(navigation, 0, extent);
        return extent;
    }

    double layoutSystem() {
        const bool side = rail();
        const double symbols = side ? (hasBattery ? 82 : 58) : 20 + 18 + 8 + 18 + (hasBattery ? 8 + 24 : 0) + (lowBattery ? 36 : 0);
        double at = side ? 6 : 4;
        const auto put = [&](const Key &key, double length) {
            place(key, at, length);
            at += length;
        };
        for (const auto &entry : tray) put(entry.item, 32);
        trayMore->button->setHidden(trayHidden.empty());
        if (!trayHidden.empty()) put(trayMore, 32);
        put(ime, 32);
        put(status, symbols);
        // 72 for the longest time, 16 to the end of the glass
        put(clock, side ? 56 : 96);
        const double span = at + 2;
        const double origin = geometry.length() - span;
        group(system, origin, span);
        if (side) {
            const double wide = geometry.thickness;
            wifi->setFrame({0, 8, wide, 18});
            speaker->setFrame({0, 32, wide, 18});
            battery->setFrame({0, 56, wide, 18});
            noon->setFrame({0, 7, wide, 20});
            hour->setFrame({0, 26, wide, 20});
        } else {
            wifi->setFrame({10, 0, 18, kBarHeight});
            speaker->setFrame({36, 0, 18, kBarHeight});
            battery->setFrame({62, 0, 24, kBarHeight});
            percent->setFrame({90, 0, 34, kBarHeight});
            hour->setFrame({8, 0, 74, kBarHeight});
        }
        noon->setHidden(!side);
        hour->setAlignment(side ? TextAlignment::Center : TextAlignment::Right);
        return origin;
    }

    void layoutAll() {
        const double from = layoutNavigation() + kSideGap;
        const double to = layoutSystem() - kSideGap;
        constexpr double pad = 6;
        const auto fit = fitTiles(std::max(0., to - from - 2 * pad), apps.size(), kAction, kNarrowest);
        const size_t tiles = fit.visible + fit.overflow;
        const double length = 2 * pad + double(tiles) * fit.slot;
        // In the middle of the screen until an end really needs the room
        const double left = std::clamp(std::round((geometry.length() - length) / 2), from, std::max(from, to - length));
        tasks.carrier->setHidden(tiles == 0);
        group(tasks, left, length);
        for (size_t i = 0; i < apps.size(); ++i) {
            auto &app = apps[i];
            app.item->button->setHidden(i >= fit.visible);
            if (i < fit.visible) {
                place(app.item, pad + double(i) * fit.slot, fit.slot, 2);
                mark(app);
            }
        }
        more->button->setHidden(!fit.overflow);
        if (fit.overflow) place(more, pad + double(fit.visible) * fit.slot, fit.slot, 2);
        if (const auto key = hovered.lock(); key && key->strip) {
            if (key->button->isHidden()) hover(key, false);
            else key->strip->lens->aim(key->seat, key->fill(true));
        }
    }

    template <typename Visit> void eachItem(Visit visit) const {
        for (const auto &key : {start, overview, search, agent, more, trayMore, ime, status, clock}) visit(key);
        for (const auto &key : spaces) visit(key);
        for (const auto &app : apps) visit(app.item);
        for (const auto &entry : tray) visit(entry.item);
    }

    // What is open or in use, one fill each
    void choose() {
        const auto open = [this](PanelId panel) { return openPanels.contains(panel); };
        const auto anchor = menuAnchor.lock();
        eachItem([](const Key &key) { key->chosen = false; });
        start->chosen = open(PanelId::StartMenu);
        overview->chosen = open(PanelId::Overview);
        search->chosen = open(PanelId::Launcher);
        agent->chosen = open(PanelId::QuickAgent) || open(PanelId::AgentHub);
        status->chosen = open(PanelId::ControlCenter);
        if (workspace >= 1 && workspace <= int(spaces.size())) spaces[size_t(workspace - 1)]->chosen = true;
        for (const auto &app : apps) {
            if (app.group.focused()) (app.item->button->isHidden() ? more : app.item)->chosen = true;
        }
        if (anchor) anchor->chosen = true;
        eachItem([this](const Key &key) { paint(key); });
    }

    void hover(const Key &key, bool inside) {
        if (down) return;
        if (!inside) {
            if (hovered.lock() != key) return;
            hovered.reset();
            hideTip();
            paint(key);
            // Let a neighbor take the lens over before it goes
            later.run([this, owner = key->strip] {
                const auto next = hovered.lock();
                if (owner && (!next || owner != next->strip)) owner->lens->clear();
                evaluate();
            });
            return;
        }
        const auto old = hovered.lock();
        hovered = key;
        if (old && old != key) {
            if (old->strip && old->strip != key->strip) old->strip->lens->clear();
            paint(old);
        }
        if (key->strip) key->strip->lens->aim(key->seat, key->fill(true));
        paint(key);
        if (openPanels.empty() && !menu.isOpen() && wantedMenu.empty()) {
            auto delay = std::chrono::steady_clock::now() < warmUntil ? 65ms : 360ms;
            tipTimer.start(delay);
        }
    }

    void hideTip() {
        tipTimer.stop();
        if (!tipHolder->isHidden()) {
            warmUntil = std::chrono::steady_clock::now() + 420ms;
            tipHolder->setHidden(true);
        }
    }

    RectD anchorOf(const Key &key) const {
        const RectD &bar = geometry.bar;
        if (!key || !key->strip) {
            return {geometry.surfaceOrigin.x + bar.right() - 1, geometry.surfaceOrigin.y + bar.bottom() - 1, 1, 1};
        }
        const auto &frame = key->strip->frame;
        const auto &box = key->box;
        RectD anchor = rail() ? RectD{bar.x, bar.y + frame.y + box.y, bar.width, box.height}
                              : RectD{bar.x + frame.x + box.x, bar.y, box.width, bar.height};
        anchor.x += geometry.surfaceOrigin.x;
        anchor.y += geometry.surfaceOrigin.y;
        return anchor;
    }

    void updateTip() {
        const auto key = hovered.lock();
        if (!key || !shown || !openPanels.empty() || menu.isOpen() || !wantedMenu.empty() ||
            key->button->isHidden() || key->button->isTracking() || key->tip.empty()) {
            return hideTip();
        }
        tipWord->setText(key->tip);
        const double width = std::min({rail() ? 240. : kTipWidth, outputSize.width - 24, std::ceil(tipWord->width()) + 2 * kTipPad});
        constexpr double height = kTipHeight;
        auto anchor = anchorOf(key);
        if (key == desktop) {
            anchor = {geometry.surfaceOrigin.x + geometry.bar.x, geometry.surfaceOrigin.y + geometry.bar.y,
                      geometry.bar.width, geometry.bar.height};
            if (rail()) {
                anchor.y = anchor.bottom() - 1;
                anchor.height = 1;
            } else {
                anchor.x = anchor.right() - 1;
                anchor.width = 1;
            }
        }
        auto origin = popupOrigin(geometry.edge, anchor, {width, height}, outputSize);
        origin.x -= geometry.surfaceOrigin.x;
        origin.y -= geometry.surfaceOrigin.y;
        tipHolder->setFrame({origin.x, origin.y, width, height});
        tip->setFrame({0, 0, width, height});
        tipWord->setFrame({kTipPad, 0, width - 2 * kTipPad, height});
        if (tipHolder->isHidden()) {
            View::performWithoutAnimation([this] {
                tipHolder->setAlpha(.02);
                tipHolder->setHidden(false);
            });
            View::animate(.09, 0, AnimationOptions(AnimationCurve::EaseOut), [this] { tipHolder->setAlpha(1); });
        }
    }

    void openMenu(const Key &anchor, MenuPopup::Request request) {
        hideTip();
        wantedMenu.clear();
        request.edge = geometry.edge;
        request.output = output;
        request.anchor = anchorOf(anchor);
        request.image = anchor->image;
        request.onClosed = [this, closed = std::move(request.onClosed)] {
            if (closed) closed();
            menuAnchor.reset();
            if (down) return;
            if (prefs.autoHide) extendGrace(kLeaveGrace);
            syncSoon(DirtyPanels);
        };
        menu.open(std::move(request));
        menuAnchor = anchor;
        choose();
    }

    std::vector<std::string> pinIds() const {
        std::vector<std::string> ids;
        if (auto *service = context.services.apps) {
            for (const auto *entry : service->pinned(kPins)) ids.push_back(entry->id);
        }
        return ids;
    }

    void openAppMenu(const App &app) {
        enum { Launch = 1, Pin, Unpin, Park, Close, Action = 100, Window = 1000 };
        const auto &group = app.group;
        MenuPopup::Request request;
        request.owner = "app:" + group.key;
        request.title = group.label;
        if (group.windows.size() > 1) request.detail = "창 " + std::to_string(group.windows.size()) + "개";
        auto &rootMenu = request.root;
        if (group.windows.size() > 1 && context.services.hypr) {
            const auto &windows = context.services.hypr->windows();
            for (size_t i = 0; i < group.windows.size(); ++i) {
                const auto it = std::ranges::find(windows, group.windows[i], &HyprWindow::address);
                if (it == windows.end()) continue;
                auto row = menuEntry(Window + int(i), it->title.empty() ? group.label : it->title);
                row.toggle = MenuItem::Toggle::Radio;
                row.checked = it->address == group.focusedWindow;
                rootMenu.children.push_back(std::move(row));
            }
            divide(rootMenu);
        }

        auto *service = context.services.apps;
        const auto *entry = service && !group.appId.empty() ? service->byId(group.appId) : nullptr;
        std::vector<std::string> actions;
        const auto add = [&](int id, const std::string &label, const std::string &symbol) {
            rootMenu.children.push_back(menuEntry(id, label));
            request.symbols.emplace(id, symbol);
        };
        if (entry) {
            add(Launch, group.running() ? "새 창 열기" : "열기", group.running() ? "plus.square.on.square" : "arrow.up.right");
            for (const auto &action : entry->actions) {
                if (action.id == "new-window") continue;
                add(Action + int(actions.size()), action.name, "arrow.up.right");
                actions.push_back(action.id);
            }
            divide(rootMenu);
            if (group.pinned) add(Unpin, "고정 해제", "pin.slash");
            else add(Pin, "작업 표시줄에 고정", "pin");
        }
        if (group.running()) {
            add(Park, "버블로 보관", "archivebox");
            divide(rootMenu);
            add(Close, group.windows.size() > 1 ? "모든 창 닫기" : "창 닫기", "xmark.circle");
            request.closing = {Close};
        }
        request.onPick = [this, group, actions](int id) {
            auto *apps = context.services.apps;
            auto *hypr = context.services.hypr;
            const auto *entry = apps && !group.appId.empty() ? apps->byId(group.appId) : nullptr;
            if (id >= Window) {
                if (hypr && size_t(id - Window) < group.windows.size()) hypr->focusWindow(group.windows[size_t(id - Window)]);
            } else if (id >= Action && entry && size_t(id - Action) < actions.size()) {
                apps->launchAction(*entry, actions[size_t(id - Action)]);
            } else if (id == Launch && entry) {
                apps->launch(*entry);
            } else if ((id == Pin || id == Unpin) && entry) {
                auto ids = pinIds();
                std::erase(ids, group.appId);
                if (id == Pin) {
                    if (ids.size() >= kPins) ids.pop_back();
                    ids.push_back(group.appId);
                }
                apps->setPinnedIds(ids);
                syncSoon(DirtyApps);
            } else if (id == Park && hypr) {
                hypr->parkToBubble(group.focused() ? group.focusedWindow : group.primaryWindow);
            } else if (id == Close && hypr) {
                for (const auto &address : group.windows) hypr->closeWindow(address);
            }
        };
        if (!rootMenu.children.empty()) openMenu(app.item, std::move(request));
    }

    Key trayAnchor(const std::string &key) const {
        const auto it = std::ranges::find(tray, key, &Tray::key);
        return it == tray.end() ? trayMore : it->item;
    }

    void trayTapped(const std::string &key, Click click) {
        auto *service = context.services.tray;
        if (!service || !service->item(key)) return;
        const RectD anchor = anchorOf(trayAnchor(key));
        const auto position = outputInfo().position;
        const int x = int(std::lround(position.x + anchor.x + anchor.width / 2));
        const int y = int(std::lround(position.y + anchor.y + anchor.height / 2));
        if (click == Click::Right) openTrayMenu(key);
        else if (click == Click::Middle) service->secondaryActivate(key, x, y);
        else service->activate(key, x, y, later.guard([this, key] { openTrayMenu(key); }));
    }

    void openTrayMenu(const std::string &key) {
        auto *service = context.services.tray;
        const auto *item = service ? service->item(key) : nullptr;
        if (!item) return;
        if (item->menuPath.empty()) {
            const auto anchor = anchorOf(trayAnchor(key));
            const auto position = outputInfo().position;
            service->contextMenu(key, int(std::lround(position.x + anchor.x + anchor.width / 2)), int(std::lround(position.y + anchor.y)));
            return;
        }
        wantedMenu = key;
        hideTip();
        service->fetchMenu(key, later.guard([this, key](bool ok, const MenuItem &tree) {
            later.run([this, ok, key, tree] {
                if (wantedMenu != key || down) return;
                wantedMenu.clear();
                if (ok && shown && context.services.tray->item(key)) showTrayMenu(key, tree);
                else evaluate();
            });
        }));
    }

    void showTrayMenu(const std::string &key, const MenuItem &tree) {
        auto *service = context.services.tray;
        const auto *item = service->item(key);
        if (!item) return;
        MenuPopup::Request request;
        request.owner = key;
        request.title = !item->title.empty() ? item->title : item->id;
        request.root = tree;
        request.onPick = [service, key](int id) { service->clickMenuItem(key, id); };
        request.onLevel = [this, service, key](int id) {
            service->menuOpened(key, id);
            service->fetchMenu(key, later.guard([this, key, id](bool ok, const MenuItem &level) {
                if (ok && menu.isOpen() && menu.owner() == key) menu.fill(id, level.children);
            }), id);
        };
        request.onClosed = [service, key] { service->menuClosed(key); };
        openMenu(trayAnchor(key), std::move(request));
        service->menuOpened(key);
    }

    void openTrayOverflow() {
        auto *service = context.services.tray;
        if (!service) return;
        MenuPopup::Request request;
        request.owner = "tray";
        request.title = "숨겨진 아이콘";
        const auto keys = trayHidden;
        for (size_t i = 0; i < keys.size(); ++i) {
            const auto *item = service->item(keys[i]);
            if (!item) continue;
            auto row = menuEntry(int(i) + 1, !item->title.empty() ? item->title : item->id);
            if (auto *apps = context.services.apps) row.icon = service->icon(item->key, int(std::lround(16 * iconScale)), apps->icons());
            request.root.children.push_back(std::move(row));
        }
        request.onPick = [this, keys](int id) {
            if (id > 0 && size_t(id) <= keys.size()) trayTapped(keys[size_t(id - 1)], Click::Left);
        };
        if (!request.root.children.empty()) openMenu(trayMore, std::move(request));
    }

    // Pixel unlock. The shared transform grows from the display center. The outermost controls
    // lead the middle by 60 ms. Keep glass in the compositor from the very first frame.
    struct Arrival {
        Box view;
        double delay, from = 0;
    };

    std::vector<Arrival> arrivals() {
        const double half = std::max(1., geometry.length() / 2);
        const auto delay = [half](double at) { return kUnlockSweep * (1 - std::clamp(std::abs(at - half) / half, 0., 1.)); };
        std::vector<Arrival> all;
        all.push_back({desktop->button, 0});
        for (auto *strip : strips()) {
            const auto &box = strip->frame;
            const double start = rail() ? box.y : box.x, end = rail() ? box.bottom() : box.right();
            all.push_back({strip->carrier, std::min(delay(start), delay(end)), .02});
            for (const auto &view : strip->glass->contentView()->subviews()) {
                if (dynamic_cast<const Control *>(view.get())) {
                    all.push_back({view, delay(start + (rail() ? view->center().y : view->center().x))});
                }
            }
        }
        return all;
    }

    // Smaller, and as far towards the middle of the screen as the surface has room for
    ipr::Transform3D gathered() const {
        auto low = ipr::Transform3D::scale(kUnlockScale, kUnlockScale);
        const double screen = rail() ? outputSize.width : outputSize.height;
        const double surface = rail() ? geometry.surfaceWidth : geometry.surfaceHeight;
        const double thick = geometry.thickness, room = surface - kEdgeMargin - thick + thick * (1 - kUnlockScale) / 2;
        const double way = std::min((1 - kUnlockScale) * (screen / 2 - kEdgeMargin - thick / 2), room);
        (rail() ? low.m41 : low.m42) = geometry.edge == BarEdge::Bottom || geometry.edge == BarEdge::Right ? -way : way;
        return low;
    }

    // Long enough to be seen where windows send the bar away again. One that stays needs no timer.
    void stayForUnlock() {
        if (prefs.autoHide) {
            extendGrace(kUnlockGrace);
        }
    }

    void prepareUnlockReveal() {
        if (down || !enabled) {
            return;
        }
        stayForUnlock();
        hideTip();
        hideTimer.stop();
        if (!shown) {
            shown = true;
            if (dirtyMask != DirtyNone) {
                sync();
            }
            refreshClock();
            host->show();
            if (sensor) {
                sensor->hide();
            }
        }
        View::performWithoutAnimation([this] {
            stage->setCenter(restCenter());
            stage->setTransform(gathered());
            for (const auto &arrival : arrivals()) {
                arrival.view->setAlpha(arrival.from);
            }
        });
    }

    void playUnlockReveal() {
        if (down || !enabled || !shown) {
            return;
        }
        stayForUnlock();
        // Once the lock screen's picture has begun to clear. Fast at first and slower all the way, without a bounce: a
        // spring that is let go at the speed of its own decay.
        View::animateSpring(kUnlockGrow, 0, 2 * std::numbers::pi / kUnlockGrow, kUnlockWait, {}, [this] {
            stage->setTransform(ipr::Transform3D::identity);
        });
        for (const auto &arrival : arrivals()) {
            View::animate(0.1, kUnlockWait + arrival.delay, AnimationOptions(AnimationCurve::EaseOut), [&] { arrival.view->setAlpha(1); });
        }
    }

    void shutdown() {
        if (std::exchange(down, true)) return;
        connections.clear();
        reserve();
        for (auto *timer : {&clockTimer, &graceTimer, &hideTimer, &tipTimer}) timer->stop();
        menu.closeNow();
        shown = false;
        host->hide();
        if (sensor) sensor->hide();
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
void TaskbarPanel::prepareUnlockReveal() {
    impl_->prepareUnlockReveal();
}
void TaskbarPanel::playUnlockReveal() {
    impl_->playUnlockReveal();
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
