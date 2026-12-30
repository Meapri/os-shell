// The whole desktop shell in one process: every service, every panel, and what connects them. All of it runs
// on one thread and one epoll loop, and sleeps until something happens.
#pragma once

#include "daemon/click_catcher.hpp"
#include "os_shell/agent/agent_hub_panel.hpp"
#include "os_shell/agent/quick_agent_panel.hpp"
#include "os_shell/bar/overview_panel.hpp"
#include "os_shell/bar/spatial_ring_panel.hpp"
#include "os_shell/bar/taskbar_panel.hpp"
#include "os_shell/core/edge_bubbles_panel.hpp"
#include "os_shell/core/ipc_server.hpp"
#include "os_shell/core/osd_panel.hpp"
#include "os_shell/core/shell_commands.hpp"
#include "os_shell/core/snap_preview_panel.hpp"
#include "os_shell/core/wallpaper_panel.hpp"
#include "os_shell/core/window_corner_controls.hpp"
#include "os_shell/menus/menus.hpp"
#include "os_shell/shell_context.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace os_shell {

struct ShellOptions {
    // Looks at the tray and the notifications of another shell instead of being the one that owns them
    bool readOnlyBus = false;
    // Vulkan validation; what it finds goes to stderr and makes the exit status 1
    bool validates = false;
};

class Shell {
public:
    explicit Shell(ShellOptions options);
    ~Shell();
    Shell(const Shell &) = delete;
    Shell &operator=(const Shell &) = delete;

    // Until SIGTERM, SIGINT, the command `quit` or the end of the compositor. Returns the exit status.
    // Both signals have to be blocked in every thread already.
    int run();

private:
    // The members of a destroyed Shell go in reverse: panels before the device, the device before the
    // connection. ~Shell takes the panels down first, while everything they refer to is still there.
    struct Services {
        explicit Services(os_services::BusRole role) : tray(role), notifications(role) {}
        os_services::HyprlandService hypr;
        os_services::ToplevelService toplevel;
        os_services::DesktopAppsService apps;
        os_services::SniTrayService tray;
        os_services::NotificationService notifications;
        os_services::MprisService mpris;
        os_services::SystemControlService system;
        os_services::AgentService agent;
        os_services::ScreencopyService screencopy;
    };
    struct Panels {
        explicit Panels(ShellContext &context);
        ~Panels();
        template <typename Visit> void each(Visit &&visit) {
            visit(wallpaper), visit(taskbar), visit(osd), visit(bubbles), visit(corners), visit(snap), visit(start);
            visit(launcher), visit(control), visit(toasts), visit(session), visit(quick), visit(hub), visit(ring);
            visit(overview);
        }
        core::WallpaperPanel wallpaper;
        bar::TaskbarPanel taskbar;
        core::OsdPanel osd;
        core::EdgeBubblesPanel bubbles;
        core::WindowCornerControlsPanel corners;
        core::SnapPreviewPanel snap;
        StartMenuPanel start;
        LauncherPanel launcher;
        ControlCenterPanel control;
        NotificationsPanel toasts;
        SessionMenuPanel session;
        QuickAgentPanel quick;
        AgentHubPanel hub;
        bar::SpatialRingPanel ring;
        bar::OverviewPanel overview;
    };
    // What the panels have to know about each other. Compared after every pass of the loop, so it does not
    // matter which way a popup opened or closed: a command, a click, Escape, or its output going away.
    struct State {
        unsigned openPopups = 0; // one bit per PanelId
        bool barMenu = false;
        os_services::Insets reserved;
    };

    bool connect();
    void serve(os_services::Service &service);
    void startServices();
    void wireActions();
    void reconcile();

    bool isOpen(PanelId panel) const;
    void close(PanelId panel);
    void toggle(PanelId panel);
    void closeAllExcept(std::optional<PanelId> kept);
    // Before any popup opens: closes the others
    void willOpen(PanelId panel);
    void openSettings();
    void setAppearance();
    void revealDesktop(bool prepareOnly = false);
    std::string status();

    const ShellOptions options_;
    std::unique_ptr<uiui::wayland::WaylandApp> app_;
    std::shared_ptr<ipr::vulkan::Device> device_;
    std::unique_ptr<Services> services_;
    os_services::Reactor reactor_; // of the programs the shell itself starts
    os_services::ProcessRunner processes_{reactor_};
    std::vector<std::unique_ptr<uiui::wayland::EventLoop::Watch>> watches_;
    int signals_ = -1;

    std::unique_ptr<ShellContext> context_;
    std::unique_ptr<core::ShellCommands> commands_;
    std::unique_ptr<core::IpcServer> ipc_;
    std::unique_ptr<Panels> panels_;
    std::unique_ptr<ClickCatcher> catcher_;
    std::unique_ptr<uiui::wayland::Timer> revealFallback_;
    bool revealPrepared_ = false;
    State state_;
};

} // namespace os_shell
