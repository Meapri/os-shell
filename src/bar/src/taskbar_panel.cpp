#include "os_shell/bar/taskbar_panel.hpp"

#include "Vulkan/LayerRenderer.h"
#include "menu_popup.hpp"
#include "window_preview_popup.hpp"

#include <malloc.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <unordered_set>
#include <utility>

namespace os_shell::bar {
using namespace uiui;
using namespace std::chrono_literals;
using os_services::HyprWindow;
using os_services::MenuItem;

namespace {
using Click = ui::Button;
using ui::Badge;
using ui::IconView;
using ui::kInset;
using Text = std::shared_ptr<Label>;
using Picture = std::shared_ptr<const Image>;
using Box = std::shared_ptr<View>;
static_assert(kBarHeight == kRailWidth); // one measure for whatever is round
constexpr size_t kPins = 8;
constexpr double kPill = kBarHeight - 2 * kInset, kCell = kPill + 4, kNarrowest = 30; // what is chosen, and its share of the bar
constexpr const char *kOverflow = "tray"; // the owner of the menu with the icons that have no room
constexpr double kIcon = 24, kFullBleed = .88, kTrayIcon = 16;
constexpr double kRaise = 2, kDot = 10 / 3.; // an app makes way for the dot below it
constexpr double kTipHeight = 28, kTipPad = 12, kTipWidth = 300;
constexpr double kSlideIn = .28, kSlideInPush = .45, kSlideInFade = .11;
constexpr double kSlideOut = .21, kSlideOutPush = .28, kSlideOutFade = .15, kSlideOutFadeDelay = .04;
constexpr double kSlideScale = .985;
constexpr int kRevealLooks = 60;
constexpr auto kTipWait = 340ms, kTipNext = 65ms, kTipWarm = 420ms; // the first one, the next ones, and how long they are next
constexpr auto kLookAhead = 200ms; // into the first wait: a preview then has its pictures from the start
constexpr auto kPreviewLeave = 140ms, kPreviewAim = 300ms; // the pointer went away from it, or is on its way to it
constexpr auto kMenuPatience = 4s; // for the menu of an app: one that comes later takes the keyboard out of the blue
constexpr auto kRevealGrace = 800ms, kLeaveGrace = 220ms, kUnlockGrace = 2600ms;
constexpr auto kEmptySpaceWait = 280ms, kHideTrimWait = 220ms; // stay out of workspace slide frames
constexpr double kUnlockScale = .74, kUnlockGrow = .45, kUnlockPush = .35, kUnlockWait = .065, kUnlockSweep = .07, kUnlockFade = .14;
constexpr double kLockScale = .77, kLockSink = .24, kLockWait = .02, kLockFade = .115;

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

// Tells when the time of day jumps: somebody set the clock, or the machine slept, and the bar's timer with it. It costs
// nothing until then.
class ClockJump final {
    public:
    ClockJump(wayland::EventLoop &loop, std::function<void()> handler) : handler_(std::move(handler)) {
        fd_ = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
        if (fd_ < 0) return;
        arm();
        watch_ = loop.watch(fd_, EPOLLIN, [this](uint32_t) {
            uint64_t expirations = 0;
            if (read(fd_, &expirations, sizeof(expirations)) < 0 && errno != ECANCELED) return;
            arm();
            handler_();
        });
    }
    ~ClockJump() {
        watch_.reset();
        if (fd_ >= 0) close(fd_);
    }
    ClockJump(const ClockJump &) = delete;
    ClockJump &operator=(const ClockJump &) = delete;

    private:
    void arm() const {
        itimerspec never{};
        never.it_value.tv_sec = std::numeric_limits<time_t>::max();
        timerfd_settime(fd_, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &never, nullptr);
    }
    int fd_ = -1;
    std::function<void()> handler_;
    std::unique_ptr<wayland::EventLoop::Watch> watch_;
};

// What the pointer carries from thing to thing on one piece of glass: a wash of ink, dimmer than the pill of what is chosen.
class Wash final {
    public:
    Wash() { view->setAlpha(0); }
    const Box view = ui::plate(0, ui::color::hover());

    void aim(const RectD &seat, double radius) {
        if (target_ == seat) return;
        const auto move = [&] {
            ui::place(*view, seat);
            ui::setRadius(*view, radius, ui::isCircle(seat.width, seat.height, radius));
        };
        std::exchange(target_, seat) ? ui::easeOut(.16, move) : View::performWithoutAnimation(move);
    }
    // What is chosen has its pill already
    void light(bool chosen, bool pressed) {
        const auto &fill = pressed ? ui::color::pressed() : ui::color::hover();
        if (view->backgroundColor() != fill) view->setBackgroundColor(fill);
        fade(chosen ? 0 : 1, .08);
    }
    void clear() {
        target_.reset();
        fade(0, .11);
    }

    private:
    void fade(double alpha, double seconds) {
        if (std::exchange(shown_, alpha) == alpha) return;
        View::animate(seconds, 0, AnimationOptions(AnimationCurve::EaseOut), [&] { view->setAlpha(alpha); });
    }
    std::optional<RectD> target_;
    double shown_ = 0;
};

// One piece of glass of the bar
struct Strip {
    Box carrier = std::make_shared<View>();
    std::shared_ptr<VisualEffectView> glass = ui::glass(kBarHeight / 2.);
    Wash wash;
    RectD frame;

    void attach(const Box &stage) {
        stage->addSubview(carrier);
        carrier->addSubview(glass);
        add(wash.view);
    }
    void add(const Box &view) const { ui::lay(*glass, view); }

    void place(RectD box) {
        frame = box;
        carrier->setFrame(ui::rect(box));
        const ipr::Rect local{0, 0, box.width, box.height};
        glass->setFrame(local);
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
    explicit Item(Strip *owner) : strip(owner), button(ui::ActionButton::create()) {}
    Strip *strip;
    std::shared_ptr<ui::ActionButton> button;
    std::shared_ptr<IconView> glyph;
    Text word;
    RectD box, seat; // in the strip: what takes the pointer, and where a state shows in it
    double radius = 0; // of the seat
    std::string tip;
    Picture image;
    bool chosen = false;

    const std::shared_ptr<IconView> &picture() {
        if (!glyph) button->add(glyph = IconView::create());
        return glyph;
    }
    void say(const std::string &text, double size = 12.5, FontWeight weight = FontWeight::Medium) {
        if (!word) button->add(word = ui::label("", size, weight, ui::color::ink()));
        ui::setText(*word, text);
    }
};

using Key = std::shared_ptr<Item>;
struct App {
    AppGroup group;
    Key item;
    Box dot;
    std::shared_ptr<Badge> alarm;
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
        : context(shell), output(std::move(wantedOutput)), later(shell.app.loop()), menu(shell), preview(shell),
          clockTimer(shell.app.loop(), [this] { refreshClock(); }), graceTimer(shell.app.loop(), [this] { evaluate(); }),
          hideTimer(shell.app.loop(), [this] { finishHide(); }),
          trimTimer(shell.app.loop(), [this] { trimHiddenResources(); }),
          emptyRevealTimer(shell.app.loop(), [this] { evaluate(true); }),
          revealTimer(shell.app.loop(), [this] { revealWhenSeen(); }),
          tipTimer(shell.app.loop(), [this] { updateTip(); }),
          aheadTimer(shell.app.loop(), [this] { lookAhead(); }),
          previewHideTimer(shell.app.loop(), [this] { if (!preview.isPointerInside()) hidePreview(); }),
          menuTimer(shell.app.loop(), [this] { forgetMenu(); }), clockJump(shell.app.loop(), [this] { if (shown) refreshClock(); }) {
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
        host->setClosedHandler([this] { later.run([this] { outputLost(); }); });
        applyGeometry();
        connect();
        orphaned = !hasScreen();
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
    Strip navigation, windows, launch, tasks, assistant, system; // in their order along the bar
    Key start, overview, agent, more, trayMore, ime, status, clock, desktop;
    std::array<Key, os_services::kUserWorkspaces> spaces;
    std::shared_ptr<IconView> wifi = IconView::create(), speaker = IconView::create(), battery = IconView::create();
    Text percent = ui::label("", 11.5, FontWeight::Semibold, ui::color::ink(), TextAlignment::Left);
    Text day = ui::label("", 11, FontWeight::Medium, ui::color::ink());
    Text hour = ui::label("", 12.5, FontWeight::Semibold, ui::color::ink());
    std::shared_ptr<Badge> count = Badge::create(); // of the agents at work
    bool hasBattery = false, lowBattery = false;
    int agents = -1;
    std::vector<App> apps;
    PinnedApps pins;
    std::vector<Tray> tray;
    std::vector<std::string> trayHidden;
    std::vector<AppGroup> lastAppGroups;
    std::map<std::string, Picture> icons;
    double iconScale = 0;
    int workspace = -1;
    std::array<int, os_services::kUserWorkspaces> spaceCounts = [] {
        std::array<int, os_services::kUserWorkspaces> a{};
        a.fill(-1);
        return a;
    }();
    std::optional<RectD> lastInputRect;
    std::optional<os_services::Insets> lastReserved;

    Box tipHolder = std::make_shared<View>();
    std::shared_ptr<VisualEffectView> tip = ui::glass(kTipHeight / 2);
    Text tipWord = ui::label("", 12, FontWeight::Medium, ui::color::ink());
    std::weak_ptr<Item> hovered, menuAnchor;
    std::weak_ptr<Item> quiet; // was pressed: no preview over what that did, until the pointer has left it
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
    WindowPreviewPopup preview;
    struct Step {
        std::chrono::steady_clock::time_point time;
        PointD at;
    };
    std::array<Step, 8> trail{}; // where the pointer last was on the output, the latest first
    bool aiming = false;         // at the preview, over an icon that is only on the way
    bool desktopPeeking = false; // Aero Peek from hovering the Show Desktop corner
    std::string wantedMenu; // of a tray icon, while its app is asked for it
    std::string trayMenu;   // whose menu was the last to open, if it was an icon's
    MenuRefresh menuRefresh;
    uint64_t menuTurn = 0;
    wayland::Timer clockTimer, graceTimer, hideTimer, trimTimer, emptyRevealTimer, revealTimer, tipTimer, aheadTimer, previewHideTimer, menuTimer,
        refreshTimer{context.app.loop(), [this] { refetchMenu(); }};
    bool pendingReveal = false;
    bool settledOnce = false;
    std::chrono::steady_clock::time_point lastWorkspaceSwitch{};
    uint64_t revealFramesBefore = 0;
    int revealLooks = 0;
    ClockJump clockJump;
    ui::Connections connections;

    std::array<Strip *, 6> strips() { return {&navigation, &windows, &launch, &tasks, &assistant, &system}; }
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
            if (down) {
                quiet = key;
                hideTip();
                hidePreview();
            }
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
                hidePreview();
                action(button);
                evaluate();
            });
        });
        if (strip) strip->add(button);
        else root->addSubview(button);
        return item;
    }

    // The pill of what is chosen, and the pointer's wash on what is not
    void paint(const Key &key) {
        if (key->strip && hovered.lock() == key) key->strip->wash.light(key->chosen, key->button->isHighlighted());
        key->button->choose(key->chosen, .11);
    }

    void build() {
        root->addSubview(stage);
        for (auto *strip : strips()) strip->attach(stage);
        root->reach = [this](ipr::Point at) { return reach(at); };
        root->onBackgroundTap = [this](Click, PointD) {
            if (!openPanels.empty()) later.run([this] { act(context.actions.closeAllPopups); });
        };
        root->onPointerMove = [this](PointD at) { pointerMoved(at); };
        root->onPointerInside = [this](bool inside) {
            pointerInside = inside;
            if (!inside) quiet.reset();
            if (inside) {
                if (!clockTimer.isActive()) refreshClock();
            } else if (prefs.autoHide) {
                extendGrace(kLeaveGrace);
            }
            later.run([this] { evaluate(); });
        };
        root->onLayout = [this] { later.run([this] { outputResized(); }); };

        buildNavigation();
        more = make(&tasks, "모든 창 보기", [this](Click click) {
            if (click == Click::Left) act(context.actions.openOverview, true);
        });
        buildSystem();

        desktop = make(nullptr, "바탕 화면 보기", [this](Click click) {
            if (click == Click::Left && context.services.hypr) {
                endDesktopPeek(true);
                context.services.hypr->toggleShowDesktop();
            }
        });

        tipHolder->setHidden(true);
        tipHolder->setUserInteractionEnabled(false);
        root->addSubview(tipHolder);
        tipHolder->addSubview(tip);
        ui::lay(*tip, tipWord);
    }

    void buildNavigation() {
        start = make(&launch, "시작", [this](Click click) { if (click == Click::Left) toggle(PanelId::StartMenu); });
        overview = make(&windows, "열린 창", [this](Click click) {
            if (click == Click::Left) act(context.actions.openOverview, true);
        });
        agent = make(&assistant, "에이전트", [this](Click click) {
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
        for (const auto *strip : {&navigation, &windows}) {
            Wheel::attach(strip->carrier, [this](int steps) { later.run([this, steps] { walkSpaces(steps); }); });
        }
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
        for (const Box &view : std::initializer_list<Box>{day, hour}) clock->button->add(view);
        for (auto &key : {clock, status}) {
            Wheel::attach(key->button, [this](int steps) {
                if (context.services.system) context.services.system->adjustVolume(steps * .04);
            });
        }
    }

    void configure() {
        overview->picture()->setSymbol("square.on.square", 16, ImageSymbolWeight::Semibold);
        start->picture()->setSymbol("square.grid.2x2.fill", 16.5, ImageSymbolWeight::Semibold);
        agent->picture()->setSymbol("sparkle", 16.5, ImageSymbolWeight::Semibold);
        if (!count->superview()) agent->button->add(count);
        more->picture()->setSymbol("ellipsis", 14.5, ImageSymbolWeight::Semibold);
        trayMore->picture()->setSymbol(geometry.edge == BarEdge::Top ? "chevron.down" : geometry.edge == BarEdge::Left ? "chevron.right" :
                                       geometry.edge == BarEdge::Right ? "chevron.left" : "chevron.up", 11, ImageSymbolWeight::Semibold);
        agents = -1;
        refreshAgent();
    }

    void refreshAgent() {
        const int now = context.services.agent ? context.services.agent->runningCount() : 0;
        if (std::exchange(agents, now) == now) return;
        agent->tip = now > 0 ? "에이전트 " + std::to_string(now) + "개 실행 중" : "에이전트";
        count->show(now > 9 ? "9+" : now > 0 ? std::to_string(now) : "", {28.5, 12}); // where the star leaves room
    }

    void connect() {
        auto &s = context.services;
        if (s.hypr) {
            connections.add(s.hypr->changed, [this] { syncSoon(DirtyHypr); });
        }
        if (s.apps) {
            const auto reload = [this] {
                icons.clear();
                pins.forget();
                syncSoon(DirtyApps | DirtyTray);
            };
            connections.add(s.apps->changed, reload);
            connections.add(s.apps->iconThemeChanged, reload);
        }
        if (s.tray) {
            connections.add(s.tray->changed, [this] { syncSoon(DirtyTray); });
            connections.add(s.tray->menuChanged, [this](const std::string &key) {
                if (!menu.isOpen() || menu.owner() != key) return;
                if (const auto wait = menuRefresh.changed(MenuRefresh::Clock::now())) refreshTimer.start(*wait);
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
        preview.setAppearance(style);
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
            if (!gatheredIn) {
                stage->setTransform(shown ? ipr::Transform3D::identity : slideScale());
                stage->setAlpha(shown ? 1 : .02);
            }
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
        hidePreview();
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
        hideTip();
        hidePreview(true); // its place and its scale are the old screen's
        geometry = barGeometry(geometry.edge, prefs.autoHide, outputSize);
        applyGeometry();
        dirtyMask |= rescaled ? DirtyAll : DirtyLayout | DirtyTray;
        sync();
    }

    bool orphaned = false; // there is no screen to be on
    bool hasScreen(std::optional<std::string_view> name = {}) const {
        return std::ranges::any_of(context.app.outputs(), [&](const auto &each) { return ui::isKnown(each) && (!name || each.name == *name); });
    }
    void syncOutputs() {
        // The surfaces may have been closed while the list still had their screen: then they came back on one that was gone
        later.run([this] { if (orphaned || !hasScreen(output)) outputLost(); });
    }

    void outputLost() {
        if (down) return;
        shown = false;
        dirtyMask |= DirtyAll;
        lastInputRect.reset();
        hideTip();
        hidePreview(true);
        if (menu.isOpen()) menu.closeNow();
        orphaned = !hasScreen();
        if (orphaned) {
            hideTimer.stop();
            trimTimer.stop();
            emptyRevealTimer.stop();
            revealTimer.stop();
            pendingReveal = false;
            clockTimer.stop();
            // Their roles belong to the screen that went. Another name makes them anew when syncOutputs() finds one.
            for (auto *each : {host.get(), sensor.get()}) {
                if (!each) continue;
                each->hide();
                auto config = each->surface().layerConfig();
                config.output.clear();
                each->surface().setLayerConfig(std::move(config));
            }
            return;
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
        for (const auto *strip : {&navigation, &windows, &launch, &tasks, &assistant, &system}) {
            for (const auto &view : strip->glass->contentView()->subviews()) {
                if (auto *item = dynamic_cast<const Button *>(view.get()); item && item->isTracking()) return true;
            }
        }
        return false;
    }

    bool barBlockedByWindow() const {
        const auto *hypr = context.services.hypr;
        if (!hypr) return false;
        int activeWs = hypr->focusedWorkspace();
        for (const auto &mon : hypr->monitors()) {
            if (mon.name == output && mon.activeWorkspace != 0) {
                activeWs = mon.activeWorkspace;
                break;
            }
        }
        if (activeWs == 0) return false;
        const auto info = outputInfo();
        const PointD origin{double(info.position.x), double(info.position.y)};
        for (const auto &w : hypr->windows()) {
            if (w.workspaceId != activeWs || w.parked() || w.peeked()) continue;
            if (windowTouchesBar(w, geometry.edge, origin, outputSize)) return true;
        }
        return false;
    }

    void evaluate(bool fromEmptyTimer = false) {
        if (down || orphaned) {
            return;
        }
        const auto *hypr = context.services.hypr;
        if (hypr) {
            const int ws = hypr->focusedWorkspace();
            if (workspace != -1 && ws != 0 && ws != workspace) {
                lastWorkspaceSwitch = std::chrono::steady_clock::now();
            }
        }
        VisibilityInputs in;
        in.enabled = enabled;
        in.autoHide = prefs.autoHide;
        in.workspaceHasWindows = barBlockedByWindow();
        in.popupOpen = !openPanels.empty() || menu.isOpen() || !wantedMenu.empty() || preview.isOpen();
        in.pointerOnBar = pointerInside || preview.isPointerInside() || pressed();
        in.grace = graceTimer.isActive();
        const bool show = barShouldShow(in);
        const bool afterSlide = std::chrono::steady_clock::now() < lastWorkspaceSwitch + 380ms;
        const bool passiveEmpty = show && !shown && in.autoHide && !in.workspaceHasWindows &&
                                  !in.popupOpen && !in.pointerOnBar && !in.grace && afterSlide;
        if (passiveEmpty && settledOnce && !fromEmptyTimer) {
            if (!emptyRevealTimer.isActive()) emptyRevealTimer.start(kEmptySpaceWait);
            return;
        }
        emptyRevealTimer.stop();
        settledOnce = true;
        if (show != shown) {
            show ? reveal() : conceal();
        } else if (!show && !hideTimer.isActive()) {
            updateSensor();
        }
    }

    ipr::Point restCenter() const {
        return {geometry.bar.x + geometry.bar.width / 2, geometry.bar.y + geometry.bar.height / 2};
    }

    static ipr::Transform3D slideScale() {
        auto t = ipr::Transform3D::identity;
        t.m11 = kSlideScale;
        t.m22 = kSlideScale;
        return t;
    }

    void reveal() {
        shown = true;
        hideTimer.stop();
        trimTimer.stop();
        emptyRevealTimer.stop();
        const bool wasMapped = host->surface().isMapped();
        if (std::exchange(gatheredIn, false)) { // for the lock screen, and nobody took it back
            View::performWithoutAnimation([this] {
                stage->setTransform(ipr::Transform3D::identity);
                stage->setAlpha(1);
                for (const auto &arrival : arrivals()) arrival.view->setAlpha(1);
            });
        }
        if (dirtyMask != DirtyNone) {
            sync();
        }
        refreshClock();
        if (!wasMapped) {
            const auto away = geometry.hiddenOffset();
            const auto rest = restCenter();
            View::performWithoutAnimation([&] {
                stage->setCenter({rest.x + away.x, rest.y + away.y});
                stage->setTransform(slideScale());
                stage->setAlpha(.02);
            });
        }
        host->show();
        if (sensor) {
            sensor->hide();
        }
        if (!wasMapped) {
            if (!pendingReveal) {
                revealFramesBefore = host->surface().stats().presents;
                revealLooks = 0;
                pendingReveal = true;
            }
            revealWhenSeen();
        } else {
            animateReveal();
        }
    }

    // Start the entrance glide on the first presented frame so the compositor's map latency never eats the first 60%
    void revealWhenSeen() {
        if (!shown || !pendingReveal) return;
        if ((!host->surface().isMapped() || host->surface().stats().presents == revealFramesBefore) &&
            revealLooks++ < kRevealLooks) {
            revealTimer.start(4ms);
            return;
        }
        animateReveal();
    }

    void animateReveal() {
        revealTimer.stop();
        pendingReveal = false;
        View::animateSpring(kSlideIn, 0, kSlideInPush * 2 * std::numbers::pi / kSlideIn, 0, {}, [this] {
            stage->setCenter(restCenter());
            stage->setTransform(ipr::Transform3D::identity);
        });
        View::animate(kSlideInFade, 0, AnimationOptions(AnimationCurve::EaseOut), [this] { stage->setAlpha(1); });
    }

    void conceal() {
        shown = false;
        revealTimer.stop();
        pendingReveal = false;
        hideTip();
        hidePreview();
        const auto away = geometry.hiddenOffset();
        const auto rest = restCenter();
        View::animateSpring(kSlideOut, 0, kSlideOutPush * 2 * std::numbers::pi / kSlideOut, 0, {}, [&] {
            stage->setCenter({rest.x + away.x, rest.y + away.y});
            stage->setTransform(slideScale());
        });
        View::animate(kSlideOutFade, kSlideOutFadeDelay, AnimationOptions(AnimationCurve::EaseIn), [this] {
            stage->setAlpha(0);
        });
        hideTimer.start(std::chrono::milliseconds(int(kSlideOut * 1000) + 50));
    }

    void finishHide() {
        if (shown) {
            return;
        }
        host->hide();
        pointerInside = false;
        clockTimer.stop();
        updateSensor();
        trimTimer.start(kHideTrimWait);
    }

    void trimHiddenResources() {
        if (shown || down) return;
        if (auto *backend = dynamic_cast<wayland::IprVulkanSurfaceBackend *>(&host->surface().output())) {
            backend->vulkanRenderer().trimTransientResources();
        }
        ::malloc_trim(0);
    }

    void updateSensor() {
        const bool wanted = enabled && !down && !orphaned && !shown;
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
        // Panels: the Start menu may have changed the pins
        if (changes & (DirtyApps | DirtyHypr | DirtyPanels)) layout |= syncApps(changes & DirtyApps);
        if (changes & DirtyTray) layout |= syncTray();
        if (changes & (DirtyLayout | DirtyStatus)) layout |= refreshStatus();
        if (layout) layoutAll();
        if (layout || (changes & (DirtyPanels | DirtyHypr | DirtyApps))) choose();
        if (!openPanels.empty() || menu.isOpen()) {
            hideTip();
            hidePreview();
        } else {
            if (!tipHolder->isHidden()) updateTip();
            if (layout || (changes & (DirtyHypr | DirtyApps))) syncPreview();
        }
    }

    void refreshClock() {
        long ns = 0;
        const auto now = localNow(&ns);
        const auto time = bar::clockTime(now); // "오후 3:07"
        const auto space = time.find(' ');
        ui::setText(*day, rail() ? time.substr(0, space) : bar::clockDate(now)); // a side has no room for the date
        ui::setText(*hour, rail() ? time.substr(space + 1) : time);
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
        ime->say(hangul ? "한" : "A", 12.5, FontWeight::Semibold);
        ime->tip = hangul ? "한글 입력 · 영문으로 전환" : "영문 입력 · 한글로 전환";
        const bool silent = audio.muted || audio.volume <= .001;
        wifi->setSymbol(net.wifiEnabled ? "wifi" : "wifi.slash", 12.5, ImageSymbolWeight::Semibold);
        speaker->setSymbol(silent ? "speaker.slash.fill" : audio.volume < .34 ? "speaker.wave.1.fill" :
                           audio.volume < .67 ? "speaker.wave.2.fill" : "speaker.wave.3.fill", 12.5, ImageSymbolWeight::Semibold);
        const bool low = power.available && !power.charging() && !power.onAcPower && power.percent <= 20;
        battery->setSymbol(power.charging() ? "battery.100.bolt" : power.percent > 87 ? "battery.100" :
                           power.percent > 62 ? "battery.75" : power.percent > 37 ? "battery.50" :
                           power.percent > 10 ? "battery.25" : "battery.0", 14.5);
        if (battery->isHidden() != !power.available) battery->setHidden(!power.available);
        // The number is worth its room only when it asks for something. Otherwise the tip has it.
        const bool hidePercent = !low || rail();
        if (percent->isHidden() != hidePercent) percent->setHidden(hidePercent);
        const auto percentText = std::to_string(power.percent) + "%";
        ui::setText(*percent, percentText);
        status->tip = !net.wifiEnabled ? "Wi-Fi 꺼짐" : net.ssid.empty() ? "연결 안 됨" : net.ssid;
        if (audio.available) status->tip += audio.muted ? " · 음소거" : " · 음량 " + std::to_string(std::lround(audio.volume * 100)) + "%";
        if (power.available) status->tip += " · 배터리 " + percentText;
        const bool changed = std::exchange(hasBattery, power.available) != power.available;
        return (std::exchange(lowBattery, low) != low) || changed;
    }

    void syncSpaces() {
        auto *hypr = context.services.hypr;
        const int nextWorkspace = hypr ? hypr->focusedWorkspace() : -1;
        const bool wsChanged = std::exchange(workspace, nextWorkspace) != nextWorkspace;
        for (size_t i = 0; i < spaces.size(); ++i) {
            const int count = hypr ? hypr->userWorkspaces()[i].windows : 0;
            if (wsChanged) {
                const auto font = Font::systemFont(12.5, workspace == int(i) + 1 ? FontWeight::Medium : FontWeight::Regular);
                if (!(spaces[i]->word->font() == font)) spaces[i]->word->setFont(font);
            }
            if (std::exchange(spaceCounts[i], count) != count) {
                spaces[i]->tip = "공간 " + std::to_string(i + 1) + (count ? " · 창 " + std::to_string(count) + "개" : "");
            }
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
            double size = kIcon;
            auto source = service.icon(*entry, int(std::lround(size * iconScale)));
            if (source && ui::isFullBleed(*source)) { // give it the margin the others have
                size *= kFullBleed;
                source = service.icon(*entry, int(std::lround(size * iconScale)));
            }
            if (source) result = ui::toImage(source, double(std::max(source->width, source->height)) / size);
        }
        return result;
    }

    void remove(const Key &item) {
        if (auto owner = hovered.lock(); owner == item) hover(owner, false);
        if (menuAnchor.lock() == item) menu.close();
        item->button->onHover = {};
        item->button->removeFromSuperview();
    }

    // Where things are on an app's tile: the dot of a running one stands on the lower end of the pill
    void mark(const App &app) {
        const auto size = app.item->button->bounds().size;
        View::performWithoutAnimation([&] {
            for (const Box &view : {Box(app.item->glyph), Box(app.item->word)}) {
                if (view) ui::place(*view, {0, -kRaise, size.width, size.height});
            }
            const bool hideDot = !app.group.running();
            if (app.dot->isHidden() != hideDot) app.dot->setHidden(hideDot);
            const double dotW = app.group.windows.size() > 1 ? 9. : kDot;
            ui::place(*app.dot, {ui::snap(size.width / 2 - dotW / 2), size.height - kInset - 1 - kDot, dotW, kDot});
            ui::setRadius(*app.dot, kDot / 2, dotW <= kDot);
            const auto &dotColor = app.group.focused() ? ui::color::ink() : ui::color::mark();
            if (app.dot->backgroundColor() != dotColor) app.dot->setBackgroundColor(dotColor);
            app.alarm->show(app.group.urgent ? "!" : "", {size.width / 2 + 10.5, 10});
        });
    }

    bool syncApps(bool reload) {
        auto *service = context.services.apps;
        const auto *hypr = context.services.hypr;
        static const std::vector<AppRef> noPins;
        static const std::vector<HyprWindow> noWindows;
        const auto *active = hypr ? hypr->activeWindow() : nullptr;
        auto groups = groupApps(service ? pins.read(*service, kPins) : noPins, hypr ? hypr->windows() : noWindows, active ? active->address : "",
            [service](std::string_view name) -> std::optional<AppRef> {
                const auto *app = service ? service->forWindowClass(name) : nullptr;
                return app ? std::optional<AppRef>({app->id, app->name}) : std::nullopt;
            });
        keepOrder(groups, lastAppGroups);
        if (!reload && groups == lastAppGroups) return false;
        const bool changed = !std::ranges::equal(groups, apps, {}, &AppGroup::key, [](const App &app) { return app.group.key; });
        std::vector<App> next;
        next.reserve(groups.size());
        for (const auto &group : groups) {
            auto found = std::ranges::find(apps, group.key, [](const App &app) { return app.group.key; });
            const bool isNew = found == apps.end();
            App app;
            if (!isNew) {
                app = std::move(*found);
            } else {
                app.item = make(&tasks, "", [this, id = group.key](Click click) {
                    auto it = std::ranges::find(apps, id, [](const App &entry) { return entry.group.key; });
                    if (it != apps.end()) appTapped(*it, click);
                });
            }
            const bool visualStateChanged = isNew || reload || app.group.running() != group.running() ||
                                            app.group.focused() != group.focused() ||
                                            (app.group.windows.size() > 1) != (group.windows.size() > 1) ||
                                            app.group.urgent != group.urgent;
            const auto image = icon(group.appId);
            auto &key = app.item;
            if (image != key->image || group.label != app.group.label || reload) {
                key->image = image;
                if (image) key->picture()->setImage(image);
                else key->say(monogram(group.label), 15, FontWeight::Semibold);
                if (key->glyph && key->glyph->isHidden() != !image) key->glyph->setHidden(!image);
                if (key->word && key->word->isHidden() != bool(image)) key->word->setHidden(bool(image));
            }
            if (!app.dot) {
                key->button->add(app.dot = ui::plate(kDot / 2, ui::color::mark(), true));
                key->button->add(app.alarm = Badge::create());
            }
            key->tip = group.label;
            if (group.windows.size() > 1) key->tip += " · 창 " + std::to_string(group.windows.size()) + "개";
            else if (!group.title.empty() && group.title != group.label) key->tip += " · " + group.title;
            if (group.urgent) key->tip += " · 확인이 필요해요";
            app.group = group;
            if (!changed && visualStateChanged) mark(app);
            next.push_back(std::move(app));
        }
        bool removedAny = false;
        for (const auto &old : apps) {
            if (old.item) {
                remove(old.item);
                removedAny = true;
            }
        }
        apps = std::move(next);
        if (removedAny && icons.size() > apps.size()) {
            std::unordered_set<std::string> live;
            live.reserve(apps.size());
            for (const auto &app : apps)
                if (!app.group.appId.empty()) live.insert(app.group.appId);
            std::erase_if(icons, [&](const auto &entry) { return !live.contains(entry.first); });
        }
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
                    if (!entry.item->image) entry.item->image = ui::symbol("square.grid.2x2", 13);
                    entry.item->picture()->setImage(entry.item->image);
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
        // remove() closed the menu of an icon on the bar. One in the overflow takes its menu along as well.
        if (menu.isOpen() && (trayMenu.empty() ? menu.owner() == kOverflow && trayHidden.empty() : !service->item(trayMenu))) menu.close();
        return changed;
    }

    // Every piece of glass uses the same along/across coordinates. The buttons tile the whole of it; a state shows inside.
    void place(const Key &item, double along, double length, double wide, double radius = kPill / 2) {
        const double depth = geometry.thickness;
        const auto turn = [this](double at, double across, double wide, double deep) {
            return rail() ? RectD{across, at, deep, wide} : RectD{at, across, wide, deep};
        };
        item->box = turn(along, 0, length, depth);
        const RectD seat = turn((length - wide) / 2, kInset, wide, kPill);
        item->seat = {item->box.x + seat.x, item->box.y + seat.y, seat.width, seat.height};
        item->radius = std::min(radius, ui::capsule(seat.width, seat.height));
        item->button->setFrame(ui::rect(item->box));
        item->button->seat(seat, item->radius);
        item->button->reach = rail() ? EdgeInsets{0, kEdgeMargin, 0, kEdgeMargin} : EdgeInsets{kEdgeMargin, 0, kEdgeMargin, 0};
        const ipr::Rect whole{0, 0, item->box.width, item->box.height};
        if (item->glyph) item->glyph->setFrame(whole);
        if (item->word) item->word->setFrame(whole);
    }
    void group(Strip &strip, double along, double length) const {
        const double depth = geometry.thickness;
        strip.place(rail() ? RectD{0, along, depth, length} : RectD{along, 0, length, depth});
    }
    // A button with a round piece of glass to itself
    void round(Strip &strip, const Key &item, double along) {
        group(strip, along, kBarHeight);
        place(item, 0, kBarHeight, kPill);
    }

    double layoutNavigation() {
        double at = 0;
        for (size_t i = 0; i < spaces.size(); ++i) {
            spaces[i]->button->setHidden(narrow());
            if (!narrow()) place(spaces[i], 2 + double(i) * kCell, kCell, kPill);
        }
        navigation.carrier->setHidden(narrow());
        if (!narrow()) {
            at = 4 + double(spaces.size()) * kCell;
            group(navigation, 0, at);
            at += kGap;
        }
        round(windows, overview, at);
        return at + kBarHeight;
    }

    double layoutSystem() {
        const bool side = rail();
        const double symbols = (hasBattery ? 80 : 56) + (lowBattery && !side ? 30 : 0);
        double at = kInset;
        const auto put = [&](const Key &key, double length) {
            place(key, at, length, length - 4);
            at += length;
        };
        for (const auto &entry : tray) put(entry.item, 30);
        trayMore->button->setHidden(trayHidden.empty());
        if (!trayHidden.empty()) put(trayMore, 30);
        put(ime, 34);
        put(status, symbols);
        put(clock, side ? 46 : 92);
        const double span = at + 2;
        const double origin = geometry.length() - span;
        group(system, origin, span);
        if (side) {
            const double wide = geometry.thickness;
            wifi->setFrame({0, 5, wide, 20});
            speaker->setFrame({0, 28, wide, 20});
            battery->setFrame({0, 53, wide, 20});
            day->setFrame({0, 7, wide, 15});
            hour->setFrame({0, 22, wide, 16});
        } else {
            wifi->setFrame({5, 0, 20, kBarHeight});
            speaker->setFrame({28, 0, 20, kBarHeight});
            battery->setFrame({51, 0, 24, kBarHeight});
            percent->setFrame({77, 0, 30, kBarHeight});
            // 18 to the end of the glass
            day->setFrame({0, kBarHeight / 2. - 15, 76, 15});
            hour->setFrame({0, kBarHeight / 2. - 1, 76, 16});
        }
        for (const auto &line : {day, hour}) line->setTextAlignment(side ? TextAlignment::Center : TextAlignment::Right);
        return origin;
    }

    void layoutAll() {
        const double from = layoutNavigation() + kGap;
        const double to = layoutSystem() - kGap;
        constexpr double round_ = kBarHeight + kGap; // a round button and the way to what is next to it
        const auto fit = fitTiles(std::max(0., to - from - 2 * round_ - 4), apps.size(), kCell, kNarrowest);
        const size_t tiles = fit.visible + fit.overflow;
        const double dock = tiles ? 4 + double(tiles) * fit.slot : 0;
        const double length = tiles ? 2 * round_ + dock : round_ + kBarHeight;
        // In the middle of the screen until an end really needs the room
        const double left = std::clamp(std::round((geometry.length() - length) / 2), from, std::max(from, to - length));
        round(launch, start, left);
        round(assistant, agent, left + length - kBarHeight);
        tasks.carrier->setHidden(tiles == 0);
        group(tasks, left + round_, dock);
        const double wide = std::min(kPill, fit.slot - 4);
        for (size_t i = 0; i < apps.size(); ++i) {
            auto &app = apps[i];
            app.item->button->setHidden(i >= fit.visible);
            if (i < fit.visible) {
                place(app.item, 2 + double(i) * fit.slot, fit.slot, wide);
                mark(app);
            }
        }
        more->button->setHidden(!fit.overflow);
        if (fit.overflow) place(more, 2 + double(fit.visible) * fit.slot, fit.slot, wide);
        if (const auto key = hovered.lock(); key && key->strip) {
            if (key->button->isHidden()) hover(key, false);
            else key->strip->wash.aim(key->seat, key->radius);
        }
    }

    template <typename Visit> void eachItem(Visit visit) const {
        for (const auto &key : {start, overview, agent, more, trayMore, ime, status, clock}) visit(key);
        for (const auto &key : spaces) visit(key);
        for (const auto &app : apps) visit(app.item);
        for (const auto &entry : tray) visit(entry.item);
    }

    // What is open or in use lies on the pill
    void choose() {
        const auto open = [this](PanelId panel) { return openPanels.contains(panel); };
        const auto setChosen = [this](const Key &key, bool next) {
            if (std::exchange(key->chosen, next) != next) paint(key);
        };
        setChosen(start, open(PanelId::StartMenu));
        setChosen(overview, open(PanelId::Overview));
        setChosen(agent, open(PanelId::QuickAgent) || open(PanelId::AgentHub));
        setChosen(status, open(PanelId::ControlCenter));
        setChosen(trayMore, false);
        setChosen(ime, false);
        setChosen(clock, false);
        for (size_t i = 0; i < spaces.size(); ++i) setChosen(spaces[i], workspace == int(i) + 1);
        bool overflowFocused = false;
        for (const auto &app : apps) {
            const bool focused = app.group.focused();
            if (focused && app.item->button->isHidden()) overflowFocused = true;
            setChosen(app.item, focused && !app.item->button->isHidden());
        }
        setChosen(more, overflowFocused);
        for (const auto &entry : tray) setChosen(entry.item, false);
    }

    const App *appFor(const Key &key) const {
        if (!key) return nullptr;
        const auto it = std::ranges::find(apps, key, &App::item);
        return it == apps.end() ? nullptr : &*it;
    }

    void hidePreview(bool now = false) {
        previewHideTimer.stop();
        if (now) preview.closeNow();
        else preview.close();
    }

    // Its app has changed, or has another place. Whoever is about to close it still does.
    void syncPreview() {
        if (!preview.isOpen()) return;
        const auto it = std::ranges::find_if(apps, [this](const App &app) { return app.group.key == preview.appKey(); });
        it == apps.end() ? hidePreview() : showPreviewFor(*it);
    }

    bool tipsAllowed() const {
        return !down && shown && !gatheredIn && openPanels.empty() && !menu.isOpen() && wantedMenu.empty() && !pressed();
    }

    void showPreviewFor(const App &app) {
        if (!tipsAllowed() || !app.group.running() || app.item->button->isHidden()) return hidePreview();
        WindowPreviewPopup::Request request;
        request.appKey = app.group.key;
        request.output = output;
        request.edge = geometry.edge;
        request.anchor = anchorOf(app.item);
        request.windows = app.group.windows;
        request.onPointerInside = [this](bool inside) {
            if (down) return;
            if (inside) {
                previewHideTimer.stop();
                tipTimer.stop();
                aiming = false;
            } else if (preview.isOpen() && !hovered.lock()) {
                previewHideTimer.start(kPreviewLeave);
            }
            later.run([this] { evaluate(); });
        };
        request.onFocus = [this](const std::string &addr) {
            if (context.services.hypr) context.services.hypr->focusWindow(addr);
        };
        request.onCloseWindow = [this](const std::string &addr) {
            if (context.services.hypr) context.services.hypr->closeWindow(addr);
        };
        request.onPeek = [this](const std::string &addr) {
            if (context.services.hypr) context.services.hypr->peekWindow(addr);
        };
        request.onEndPeek = [this](bool commit) {
            if (context.services.hypr) context.services.hypr->endPeek(commit);
        };
        request.onClosed = [this] {
            if (down) return;
            warmUntil = std::chrono::steady_clock::now() + kTipWarm;
            if (prefs.autoHide && !pointerInside) extendGrace(kLeaveGrace);
            later.run([this] { evaluate(); });
        };
        preview.show(std::move(request));
        evaluate();
    }

    void pointerMoved(PointD at) {
        const auto now = std::chrono::steady_clock::now();
        std::shift_right(trail.begin(), trail.end(), 1);
        trail.front() = {now, {geometry.surfaceOrigin.x + at.x, geometry.surfaceOrigin.y + at.y}};
        if (const auto key = quiet.lock(); key && hovered.lock() != key) quiet.reset();
        if (!aiming || !preview.isOpen()) return;
        // As long as it goes on towards the preview the icon below it waits. Once it turns to the icon that has its turn.
        aiming = aimsAtPreview();
        if (tipTimer.isActive()) tipTimer.start(aiming ? kPreviewAim : kTipNext);
    }

    // From the last tenth of a second, in which a hand is not as unsteady as from one event to the next
    bool aimsAtPreview() const {
        if (!preview.isOpen()) return false;
        const auto &to = trail.front();
        const Step *from = &to;
        for (const auto &step : trail) {
            if (to.time - step.time > 100ms) break;
            from = &step;
        }
        return headsFor(geometry.edge, from->at, to.at, preview.frame());
    }

    void lookAhead() {
        if (const auto *app = appFor(hovered.lock()); app && app->group.running() && tipsAllowed()) preview.lookAhead(app->group.windows, output);
    }

    void hover(const Key &key, bool inside) {
        if (down) return;
        if (!inside) {
            if (hovered.lock() != key) return;
            hovered.reset();
            hideTip();
            if (preview.isOpen() && !preview.isPointerInside()) previewHideTimer.start(aimsAtPreview() ? kPreviewAim : kPreviewLeave);
            paint(key);
            // Let a neighbor take the wash over before it goes
            later.run([this, owner = key->strip] {
                const auto next = hovered.lock();
                if (owner && (!next || owner != next->strip)) owner->wash.clear();
                evaluate();
            });
            return;
        }
        const auto old = hovered.lock();
        hovered = key;
        previewHideTimer.stop();
        if (old && old != key) {
            if (old->strip && old->strip != key->strip) old->strip->wash.clear();
            paint(old);
            preview.forget();
        }
        if (key->strip) key->strip->wash.aim(key->seat, key->radius);
        paint(key);
        if (const auto pressedKey = quiet.lock(); pressedKey != key) quiet.reset();
        if (!tipsAllowed()) return;
        const auto *app = appFor(key);
        const bool running = app && app->group.running();
        if (running && quiet.lock()) return;
        aiming = preview.isOpen() && !(app && app->group.key == preview.appKey()) && aimsAtPreview();
        const bool warm = preview.isOpen() || std::chrono::steady_clock::now() < warmUntil;
        if (warm) lookAhead();
        else aheadTimer.start(kLookAhead);
        // One that is on its way out turns round at once. One that is open stays until the next has its turn, so that an icon
        // without windows which the pointer only passes over does not make it flicker.
        if (running && preview.isFadingOut() && app->group.key == preview.appKey()) tipTimer.start(1ms);
        else tipTimer.start(aiming ? kPreviewAim : warm ? kTipNext : kTipWait);
    }

    void endDesktopPeek(bool commit = false) {
        if (std::exchange(desktopPeeking, false) && context.services.hypr) context.services.hypr->endPeek(commit);
    }

    void hideTip() {
        tipTimer.stop();
        aheadTimer.stop();
        preview.forget();
        aiming = false;
        endDesktopPeek();
        if (!tipHolder->isHidden()) {
            warmUntil = std::chrono::steady_clock::now() + kTipWarm;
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
        aiming = false;
        const auto key = hovered.lock();
        if (!key || !tipsAllowed() || key->button->isHidden()) return hideTip();
        if (const auto *app = appFor(key); app && app->group.running()) {
            previewHideTimer.stop();
            if (quiet.lock() != key) showPreviewFor(*app);
            hideTip();
            return;
        }
        hidePreview();
        if (key->tip.empty()) return hideTip();
        ui::setText(*tipWord, key->tip);
        const double width = std::min({rail() ? 240. : kTipWidth, outputSize.width - 2 * kEndMargin, std::ceil(ui::textWidth(*tipWord)) + 2 * kTipPad});
        constexpr double height = kTipHeight;
        auto anchor = anchorOf(key);
        if (key == desktop) {
            if (quiet.lock() != key && context.services.hypr && context.services.hypr->peekWindow({})) {
                desktopPeeking = true;
            }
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

    // Nobody waits for the menu of a tray icon any more, and nothing keeps the bar for it
    void forgetMenu() {
        menuTimer.stop();
        if (std::exchange(wantedMenu, {}).empty()) return;
        later.run([this] { evaluate(); });
    }

    void refetchMenu() {
        auto *service = context.services.tray;
        if (!menu.isOpen() || trayMenu.empty() || !service) return;
        service->fetchMenu(trayMenu, later.guard([this, turn = menuTurn](bool ok, const MenuItem &tree) {
            if (turn == menuTurn) menuRefresh.answered(MenuRefresh::Clock::now(), ok && menu.update(tree));
        }));
    }

    void openMenu(const Key &anchor, MenuPopup::Request request) {
        hideTip();
        hidePreview();
        forgetMenu();
        trayMenu.clear();
        refreshTimer.stop();
        menuRefresh = {};
        ++menuTurn;
        request.edge = geometry.edge;
        request.output = output;
        request.anchor = anchorOf(anchor);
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

    void setPinned(const std::string &app, bool pinned) {
        auto &service = *context.services.apps;
        std::vector<std::string> shownPins, all;
        for (const auto *entry : service.pinned(kPins)) shownPins.push_back(entry->id);
        for (const auto &pin : service.pinnedIds()) { // one may be the class of a window
            const auto *entry = service.byId(pin);
            if (!entry || entry->noDisplay) entry = service.forWindowClass(pin);
            all.push_back(entry ? entry->id : pin);
        }
        service.setPinnedIds(changePins(std::move(shownPins), all, app, pinned, kPins));
        syncSoon(DirtyApps);
    }

    void openAppMenu(const App &app) {
        enum { Launch = 1, Show, Pin, Unpin, Park, Close, Action = 100, Window = 1000 };
        const auto &group = app.group;
        MenuPopup::Request request;
        request.owner = "app:" + group.key;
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
            add(Launch, group.running() ? "새 창" : "열기", group.running() ? "plus" : "arrow.up.right");
            for (const auto &action : entry->actions) {
                if (action.id == "new-window") continue;
                add(Action + int(actions.size()), action.name, "arrow.up.right");
                actions.push_back(action.id);
            }
        }
        if (group.running()) add(Show, "모든 창 보기", "macwindow");
        divide(rootMenu);
        if (entry) add(group.pinned ? Unpin : Pin, group.pinned ? "하단바에서 빼기" : "하단바에 고정", "pin");
        if (group.running()) {
            // The primary window is a parked one only when all of them are
            const auto *primary = context.services.hypr ? context.services.hypr->window(group.primaryWindow) : nullptr;
            if (!primary || !primary->parked()) add(Park, "버블로 보관", "archivebox");
            add(Close, "종료", "xmark");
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
            } else if (id == Show) {
                act(context.actions.openOverview, true);
            } else if ((id == Pin || id == Unpin) && entry) {
                setPinned(group.appId, id == Pin);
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
        menuTimer.start(kMenuPatience);
        hideTip();
        hidePreview();
        service->fetchMenu(key, later.guard([this, key](bool ok, const MenuItem &tree) {
            later.run([this, ok, key, tree] {
                if (wantedMenu != key || down) return;
                forgetMenu();
                if (ok && shown && context.services.tray->item(key)) showTrayMenu(key, tree);
            });
        }));
    }

    void showTrayMenu(const std::string &key, const MenuItem &tree) {
        auto *service = context.services.tray;
        const auto *item = service->item(key);
        if (!item) return;
        MenuPopup::Request request;
        request.owner = key;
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
        trayMenu = key;
        service->menuOpened(key);
    }

    void openTrayOverflow() {
        auto *service = context.services.tray;
        if (!service) return;
        MenuPopup::Request request;
        request.owner = kOverflow;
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

    bool gatheredIn = false; // in the middle of the screen, or on the way there

    // Smaller, and as far towards the middle of the screen as the surface has room for
    ipr::Transform3D gathered(double scale) const {
        auto low = ipr::Transform3D::scale(scale, scale);
        const double screen = rail() ? outputSize.width : outputSize.height;
        const double surface = rail() ? geometry.surfaceWidth : geometry.surfaceHeight;
        const double thick = geometry.thickness, room = surface - kEdgeMargin - thick + thick * (1 - scale) / 2;
        const double way = std::min((1 - scale) * (screen / 2 - kEdgeMargin - thick / 2), room);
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
        if (down || !enabled || orphaned) {
            return;
        }
        gatheredIn = true;
        stayForUnlock();
        hideTip();
        hidePreview();
        hideTimer.stop();
        revealTimer.stop();
        pendingReveal = false;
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
            stage->setTransform(gathered(kUnlockScale));
            stage->setAlpha(1);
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
        gatheredIn = false;
        // Behind the open windows, which the compositor brings out on the same curve (reveal.hpp of liquid-glass-engine):
        // soon at speed and then slower all the way, without a bounce.
        View::animateSpring(kUnlockGrow, 0, kUnlockPush * 2 * std::numbers::pi / kUnlockGrow, kUnlockWait, {}, [this] {
            stage->setTransform(ipr::Transform3D::identity);
        });
        for (const auto &arrival : arrivals()) {
            View::animate(kUnlockFade, kUnlockWait + arrival.delay, AnimationOptions(AnimationCurve::EaseOut), [&] { arrival.view->setAlpha(1); });
        }
    }

    // While the session locks the bar sinks back towards the middle of the screen together with the windows, all of it at once
    // (reveal.hpp of liquid-glass-engine), and the lock screen appears. playUnlockReveal() brings it back, or the timer of
    // the shell.
    void playLockConceal() {
        if (down || !enabled || !shown) {
            return;
        }
        stayForUnlock();
        hideTip();
        hidePreview();
        hideTimer.stop();
        revealTimer.stop();
        pendingReveal = false;
        gatheredIn = true;
        View::animateSpring(kLockSink, 0, kUnlockPush * 2 * std::numbers::pi / kLockSink, 0, {}, [this] {
            stage->setTransform(gathered(kLockScale));
        });
        for (const auto &arrival : arrivals()) {
            View::animate(kLockFade, kLockWait, AnimationOptions(AnimationCurve::EaseInOut), [&] { arrival.view->setAlpha(arrival.from); });
        }
    }

    void shutdown() {
        if (std::exchange(down, true)) return;
        connections.clear();
        reserve();
        for (auto *timer : {&clockTimer, &graceTimer, &hideTimer, &trimTimer, &emptyRevealTimer, &revealTimer, &tipTimer, &aheadTimer, &previewHideTimer, &menuTimer, &refreshTimer}) timer->stop();
        pendingReveal = false;
        endDesktopPeek();
        hidePreview(true);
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
void TaskbarPanel::syncOutputs() {
    if (impl_) impl_->syncOutputs();
}
void TaskbarPanel::setPanelOpen(PanelId panel, bool open) {
    if (open ? impl_->openPanels.insert(panel).second : impl_->openPanels.erase(panel) > 0) {
        if (open) {
            impl_->hideTip();
            impl_->hidePreview();
        } else {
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
void TaskbarPanel::playLockConceal() {
    impl_->playLockConceal();
}
void TaskbarPanel::openTrayMenu(const std::string &key) {
    peek(1000ms);
    impl_->openTrayMenu(key);
}
void TaskbarPanel::closeMenus() {
    impl_->forgetMenu();
    impl_->hideTip(); // or one that is due would still bring a preview
    impl_->hidePreview();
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
LinuxHost *TaskbarPanel::sensorHostIfCreated() const {
    return impl_->sensor.get();
}
LinuxHost *TaskbarPanel::menuHostIfCreated() const {
    return impl_->menu.overlay().hostIfCreated();
}
uint64_t TaskbarPanel::menuRetiredFrames() const {
    return impl_->menu.overlay().retiredFrames();
}
LinuxHost *TaskbarPanel::previewHostIfCreated() const {
    return impl_->preview.hostIfCreated();
}
uint64_t TaskbarPanel::previewRetiredFrames() const {
    return impl_->preview.retiredFrames();
}

} // namespace os_shell::bar
