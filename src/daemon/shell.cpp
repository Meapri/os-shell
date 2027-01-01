#include "daemon/shell.hpp"

#include "Vulkan/Device.h"
#include "os_services/paths.hpp"

#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <utility>

namespace os_shell {
namespace {

constexpr PanelId kPopups[] = {PanelId::StartMenu, PanelId::Launcher,    PanelId::ControlCenter, PanelId::QuickAgent,
                               PanelId::AgentHub,  PanelId::SessionMenu, PanelId::Overview,      PanelId::SpatialRing};
// Toasts step aside by the control center's width and a gap
constexpr int kControlCenterInset = 320;

constexpr unsigned bit(PanelId panel) { return 1u << unsigned(panel); }
constexpr unsigned kFullScreen = bit(PanelId::Overview) | bit(PanelId::SpatialRing);

bool same(const os_services::Insets &a, const os_services::Insets &b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

void complain(const char *what, const std::string &why) {
    std::fprintf(stderr, "os-shell: %s: %s\n", what, why.c_str());
}

} // namespace

Shell::Panels::Panels(ShellContext &context)
    : wallpaper(context), taskbar(context), osd(context), bubbles(context), snap(context), start(context),
      launcher(context), control(context), toasts(context), session(context), quick(context), hub(context), ring(context),
      overview(context) {}

Shell::Panels::~Panels() {
    each([](PanelInterface &panel) { panel.shutdown(); });
}

Shell::Shell(ShellOptions options) : options_(options) {}

Shell::~Shell() {
    // No command may arrive in the middle of this
    ipc_.reset();
    if (app_) app_->setOutputsChangedHandler({});
    catcher_.reset();
    panels_.reset();
    watches_.clear();
    if (signals_ >= 0) ::close(signals_);
}

int Shell::run() {
    if (!connect()) return 1;
    wireActions();
    startServices();
    catcher_ = std::make_unique<ClickCatcher>(*app_, [this] { closeAllExcept({}); });
    panels_ = std::make_unique<Panels>(*context_);
    app_->setOutputsChangedHandler([this] {
        panels_->wallpaper.syncOutputs();
        catcher_->syncOutputs();
        panels_->taskbar.syncOutputs();
    });

    // WaylandApp::run(), with a look at the panels after each pass
    auto &loop = app_->loop();
    int code = 0;
    loop.post([&] {
        reconcile();
        if (const char *runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime) {
            const std::string marker = std::string(runtime) + "/os-shell-reveal-on-start";
            if (::unlink(marker.c_str()) == 0) {
                revealDesktop();
            }
        }
    });
    while (!loop.isQuitting()) {
        loop.iterate();
        reconcile();
    }
    if (!app_->connectionError().empty()) {
        complain("lost the compositor", app_->connectionError());
        code = 1;
    }

    ipc_.reset();
    revealFallback_.reset();
    catcher_.reset();
    panels_.reset();
    if (const auto issues = device_->validationIssueCount(); options_.validates) {
        std::fprintf(stderr, "os-shell: %llu Vulkan validation issues\n", static_cast<unsigned long long>(issues));
        if (issues) code = 1;
    }
    return code;
}

bool Shell::connect() {
    std::string error;
    app_ = uiui::wayland::WaylandApp::connect(&error);
    if (!app_) {
        complain("no compositor", error);
        return false;
    }
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    signals_ = signalfd(-1, &set, SFD_NONBLOCK | SFD_CLOEXEC);
    if (signals_ < 0) {
        complain("signalfd", "failed");
        return false;
    }
    watches_.push_back(app_->loop().watch(signals_, EPOLLIN, [this](uint32_t) { app_->quit(); }));

    // Before anything can be seen, and before a name on the bus is taken: there is one shell per session
    context_ = std::make_unique<ShellContext>(ShellContext{*app_, nullptr, {}, {}});
    commands_ = std::make_unique<core::ShellCommands>(
        context_->services, context_->actions,
        core::ShellCommands::Hooks{.quit = [this] { app_->quit(); },
                                   .reloadTheme = [this] { setAppearance(); },
                                   .isPanelOpen = [this](PanelId panel) { return isOpen(panel); },
                                   .peekBar = [this](auto duration) { panels_->taskbar.peek(duration); },
                                   .revealDesktop = [this](bool prepareOnly) { revealDesktop(prepareOnly); },
                                   .concealDesktop = [this] { concealDesktop(); }}
    );
    ipc_ = std::make_unique<core::IpcServer>(app_->loop(), [this](const std::vector<std::string> &words) {
        return words[0] == "status" ? core::IpcReply::success(status()) : commands_->run(words);
    });
    if (!ipc_->start({}, &error)) {
        complain("no control socket", error);
        return false;
    }

    device_ = uiui::wayland::IprVulkanSurfaceBackend::createDevice(options_.validates);
    if (!device_) {
        complain("no graphics", "there is no usable Vulkan device");
        return false;
    }
    context_->device = device_;
    return true;
}

// ---- Services ----

void Shell::serve(os_services::Service &service) {
    watches_.push_back(app_->loop().watch(service.fd(), EPOLLIN, [&service](uint32_t) { service.dispatch(); }));
}

void Shell::startServices() {
    services_ = std::make_unique<Services>(
        options_.readOnlyBus ? os_services::BusRole::ReadOnly : os_services::BusRole::ActiveShell
    );
    auto &s = *services_;
    for (os_services::Service *service : std::initializer_list<os_services::Service *>{
             &s.hypr, &s.toplevel, &s.apps, &s.tray, &s.notifications, &s.mpris, &s.system, &s.agent, &s.screencopy}) {
        serve(*service);
    }
    watches_.push_back(app_->loop().watch(reactor_.fd(), EPOLLIN, [this](uint32_t) { reactor_.dispatch(); }));

    s.apps.ruleLauncher = [&s](const auto &app, const auto &argv, auto mode) { return s.hypr.launch(app, argv, mode); };
    s.hypr.actionFailed.connect([](const std::string &reason) { complain("Hyprland", reason); });
    s.system.failed.connect([](const std::string &reason) { complain("system", reason); });
    s.system.themeChanged.connect([this] { setAppearance(); });

    if (!s.hypr.start()) complain("Hyprland", "not reachable");
    if (!s.toplevel.start()) complain("windows", "the compositor does not list them");
    s.apps.start();
    if (!s.tray.start()) complain("tray", "no session bus");
    if (!s.notifications.start()) complain("notifications", "no session bus");
    if (!s.mpris.start()) complain("media players", "no session bus");
    s.system.start();
    s.agent.start();
    context_->services = {.hypr = &s.hypr, .toplevel = &s.toplevel, .apps = &s.apps, .tray = &s.tray,
                          .notifications = &s.notifications, .mpris = &s.mpris, .system = &s.system, .agent = &s.agent,
                          .screencopy = &s.screencopy};
}

// ---- Panels ----

void Shell::wireActions() {
    // None of these runs before the panels exist: that takes the loop
    auto &actions = context_->actions;
    actions.togglePanel = [this](PanelId panel) { toggle(panel); };
    actions.closeAllExcept = [this](PanelId panel) { closeAllExcept(panel); };
    actions.closeAllPopups = [this] { closeAllExcept({}); };
    actions.openSettings = [this] { openSettings(); };
    actions.openStartMenu = [this](bool allApps) {
        willOpen(PanelId::StartMenu);
        panels_->start.open(allApps);
    };
    actions.openQuickAgent = [this](const std::string &prompt) {
        willOpen(PanelId::QuickAgent);
        panels_->quick.openWithPrompt(prompt);
    };
    actions.openAgentHub = [this](const std::string &task) {
        willOpen(PanelId::AgentHub);
        panels_->hub.openTask(task);
    };
    actions.openOverview = [this](bool allWorkspaces) {
        willOpen(PanelId::Overview);
        panels_->overview.open(allWorkspaces);
    };
    actions.openSpatialRing = [this](int x, int y) {
        willOpen(PanelId::SpatialRing);
        panels_->ring.openAt(x, y);
    };
    actions.showOsd = [this](const std::string &symbol, const std::string &label, double value, bool muted) {
        panels_->osd.showOsd(symbol, label, value, muted);
    };
    actions.setSnapPreview = [this](const std::string &zone) { panels_->snap.setZone(zone); };
}

bool Shell::isOpen(PanelId panel) const {
    if (!panels_) return false;
    switch (panel) {
        case PanelId::StartMenu: return panels_->start.isVisible();
        case PanelId::Launcher: return panels_->launcher.isVisible();
        case PanelId::ControlCenter: return panels_->control.isVisible();
        case PanelId::QuickAgent: return panels_->quick.isVisible();
        case PanelId::AgentHub: return panels_->hub.isVisible();
        case PanelId::SessionMenu: return panels_->session.isVisible();
        case PanelId::Overview: return panels_->overview.isOpen();
        case PanelId::SpatialRing: return panels_->ring.isOpen();
    }
    return false;
}

void Shell::close(PanelId panel) {
    switch (panel) {
        case PanelId::StartMenu: return panels_->start.close();
        case PanelId::Launcher: return panels_->launcher.close();
        case PanelId::ControlCenter: return panels_->control.close();
        case PanelId::QuickAgent: return panels_->quick.hide();
        case PanelId::AgentHub: return panels_->hub.hide();
        case PanelId::SessionMenu: return panels_->session.close();
        case PanelId::Overview: return panels_->overview.close();
        case PanelId::SpatialRing: return panels_->ring.close();
    }
}

void Shell::toggle(PanelId panel) {
    if (isOpen(panel)) return close(panel);
    willOpen(panel);
    switch (panel) {
        case PanelId::StartMenu: return panels_->start.open();
        case PanelId::Launcher: return panels_->launcher.open();
        case PanelId::ControlCenter: return panels_->control.open();
        case PanelId::QuickAgent: return panels_->quick.openWithPrompt();
        case PanelId::AgentHub: return panels_->hub.openTask();
        case PanelId::SessionMenu: return panels_->session.open();
        case PanelId::Overview: return panels_->overview.open(true);
        case PanelId::SpatialRing: return panels_->ring.setVisible(true);
    }
}

void Shell::closeAllExcept(std::optional<PanelId> kept) {
    for (const PanelId panel : kPopups) {
        if (panel != kept && isOpen(panel)) close(panel);
    }
    panels_->taskbar.closeMenus();
}

void Shell::willOpen(PanelId panel) {
    closeAllExcept(panel);
    if (!(bit(panel) & kFullScreen)) armCatcher(); // those take every click themselves
}

void Shell::armCatcher() {
    const auto &taskbar = panels_->taskbar;
    const auto &g = taskbar.geometry();
    catcher_->setHole(taskbar.barHost().surface().layerConfig().output,
                      {g.surfaceOrigin.x + g.input.x, g.surfaceOrigin.y + g.input.y, g.input.width, g.input.height});
    catcher_->arm();
}

void Shell::reconcile() {
    if (!panels_) return;
    // A menu of the bar takes the keyboard as the popups do. This comes first: what it closes has to count as closed below,
    // as the loop may sleep for long after this.
    if (panels_->taskbar.isMenuOpen()) {
        for (const PanelId panel : kPopups) {
            if (isOpen(panel)) close(panel);
        }
    }
    unsigned open = 0;
    for (const PanelId panel : kPopups) open |= isOpen(panel) ? bit(panel) : 0;
    const unsigned changed = open ^ state_.openPopups;
    state_.openPopups = open;
    for (const PanelId panel : kPopups) {
        if (changed & bit(panel)) panels_->taskbar.setPanelOpen(panel, open & bit(panel));
    }
    if (changed & bit(PanelId::ControlCenter)) {
        const bool control = open & bit(PanelId::ControlCenter);
        panels_->toasts.setRightInset(control ? kControlCenterInset : 0);
        // Over a bar at the top or the bottom it opens where the bubbles are. They would lie on its buttons, and take the
        // clicks meant for those.
        panels_->bubbles.setVisible(!control || panels_->taskbar.geometry().vertical);
    }
    // After what is, and not after what changed: a popup that opens and closes within one pass changes nothing, and the
    // catcher it has left behind would take every click on the desktop from then on.
    if (const bool needed = ClickCatcher::isNeeded(open, kFullScreen); needed != catcher_->isArmed()) {
        needed ? armCatcher() : catcher_->disarm();
    }

    if (const auto &reserved = panels_->taskbar.geometry().reserved; !same(reserved, state_.reserved)) {
        state_.reserved = reserved;
        services_->hypr.setReserved(reserved);
        panels_->snap.setReserved(reserved);
    }
}

void Shell::setAppearance() {
    if (!panels_) return;
    const bool light = context_->isLight();
    panels_->each([light](PanelInterface &panel) { panel.setAppearance(light); });
}

void Shell::revealDesktop(bool prepareOnly) {
    if (!panels_) return;
    if (!revealPrepared_) {
        closeAllExcept({});
        panels_->taskbar.prepareUnlockReveal();
        revealPrepared_ = true;
    }
    if (prepareOnly) {
        revealLater();
        return;
    }
    playReveal();
}

void Shell::playReveal() {
    if (revealFallback_) revealFallback_->stop();
    if (!std::exchange(revealPrepared_, false)) panels_->taskbar.prepareUnlockReveal();
    panels_->taskbar.playUnlockReveal();
}

// The session locks, and the desktop makes way for the lock screen.
void Shell::concealDesktop() {
    if (!panels_) return;
    closeAllExcept({});
    panels_->snap.setZone("none"); // the drag ends behind the lock, where nobody says so
    revealPrepared_ = false;
    panels_->taskbar.playLockConceal();
    // Behind the lock by then, where nobody sees it: another lock screen would open onto a desktop without its bar
    revealLater();
}

// Whoever asked may be gone before the lock opens: the desktop does not stay without its bar. This only brings back the bar.
// Where no lock has come, somebody may have opened a popup by now, and that stays.
void Shell::revealLater() {
    constexpr auto kLongest = std::chrono::milliseconds(1500);
    if (!revealFallback_) revealFallback_ = std::make_unique<uiui::wayland::Timer>(app_->loop(), [this] { playReveal(); });
    revealFallback_->start(kLongest);
}

void Shell::openSettings() {
    // It is an ordinary window, and a popup would keep the keyboard from it
    closeAllExcept({});
    const std::string program = os_services::envOr("OS_SETTINGS_BIN", os_services::paths::localBin() + "/os-settings");
    // Out of this unit: its windows are not the shell's memory, and end neither with it nor because of it
    if (!processes_.detachScoped({program, "--toggle"})) complain("cannot start", program);
}

// ---- Status ----

// What ShellCommands knows, and what each surface has drawn since the start. Two answers with the same numbers
// mean that nothing was drawn in between.
std::string Shell::status() {
    using os_services::Json;
    Json out = Json::parse(commands_->status()).value_or(Json::object());
    if (!panels_) return out.dump();
    out.set("wakeups", int64_t(app_->loop().stats().wakeups));
    out.set("notificationServer", services_->notifications.isServer());
    out.set("trayWatcher", services_->tray.isWatcher());
    out.set("trayItems", int(services_->tray.items().size()));
    out.set("toasts", int(services_->notifications.toasts().size()));

    static constexpr const char *kGlass[] = {"unavailable", "idle", "preparing", "active", "fallback"};
    Json surfaces = Json::object();
    int64_t frames = 0;
    const auto add = [&](const char *name, const uiui::LinuxHost *host, uint64_t retired = 0) {
        if (!host) return;
        const auto &surface = host->surface();
        const int64_t total = int64_t(retired + surface.stats().presents);
        frames += total;
        Json entry = Json::object();
        entry.set("frames", total);
        entry.set("mapped", surface.isMapped());
        entry.set("glass", kGlass[int(surface.glass().state())]);
        // The theme, or what the glass has behind it
        entry.set("appearance", host->effectiveAppearance() == uiui::UserInterfaceStyle::Dark ? "dark" : "light");
        surfaces.set(name, std::move(entry));
    };
    // Report lazy/torn-down surfaces without instantiating their Wayland/Vulkan hosts during status queries.
    const auto addLazy = [&](const char *name, const uiui::LinuxHost *host, uint64_t retired = 0) {
        if (host) return add(name, host, retired);
        const int64_t total = int64_t(retired);
        frames += total;
        Json entry = Json::object();
        entry.set("frames", total);
        entry.set("mapped", false);
        entry.set("glass", kGlass[0]);
        entry.set("appearance", context_->isLight() ? "light" : "dark");
        surfaces.set(name, std::move(entry));
    };
    auto &p = *panels_;
    add("wallpaper", p.wallpaper.host());
    add("bar", &p.taskbar.barHost());
    addLazy("barSensor", p.taskbar.sensorHostIfCreated());
    addLazy("barMenu", p.taskbar.menuHostIfCreated(), p.taskbar.menuRetiredFrames());
    addLazy("barPreview", p.taskbar.previewHostIfCreated(), p.taskbar.previewRetiredFrames());
    addLazy("osd", p.osd.host(), p.osd.retiredFrames());
    addLazy("bubbles", p.bubbles.host());
    addLazy("bubblesTooltip", p.bubbles.tooltipHost());
    addLazy("snapPreview", p.snap.host(), p.snap.retiredFrames());
    addLazy("startMenu", p.start.host(), p.start.retiredFrames());
    addLazy("launcher", p.launcher.host(), p.launcher.retiredFrames());
    addLazy("controlCenter", p.control.host(), p.control.retiredFrames());
    addLazy("notifications", p.toasts.host());
    addLazy("sessionMenu", p.session.host(), p.session.retiredFrames());
    addLazy("spatialRing", p.ring.hostIfCreated(), p.ring.retiredFrames());
    addLazy("overview", p.overview.hostIfCreated(), p.overview.retiredFrames());
    const auto quick = p.quick.snapshot();
    const auto hub = p.hub.snapshot();
    const auto addAgent = [&](const char *name, uint64_t presents, bool onScreen) {
        frames += int64_t(presents);
        Json entry = Json::object();
        entry.set("frames", int64_t(presents));
        entry.set("mapped", onScreen);
        surfaces.set(name, std::move(entry));
    };
    addAgent("quickAgent", quick.presents, quick.onScreen);
    addAgent("agentHub", hub.presents, hub.onScreen);
    out.set("frames", frames);
    out.set("previewSpace", hub.previewSpace);
    out.set("previewFrames", int64_t(hub.previewFrames));
    out.set("surfaces", std::move(surfaces));
    return out.dump();
}

} // namespace os_shell
