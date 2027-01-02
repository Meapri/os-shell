// Hyprland state and window actions. State arrives through .socket2.sock events; .socket.sock is
// used only to fetch what an event leaves out and to run commands. Nothing is polled.
#pragma once

#include "os_services/desktop_apps_service.hpp"
#include "os_services/reactor.hpp"
#include "os_services/service.hpp"
#include "os_services/unix_socket.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace os_services {

inline constexpr int kUserWorkspaces = 5;
inline constexpr int kAgentSpaceFirst = 90;
inline constexpr int kAgentSpaceLast = 99;

struct HyprWindow {
    std::string address; // "0x55f4…"
    std::string appClass, title, initialClass;
    std::string stableId; // identifier of the window in ext_foreign_toplevel_list_v1
    int workspaceId = 0;
    std::string workspaceName;
    int monitor = -1;
    // Hyprland sends no event when the user drags or resizes a window. These follow with the next
    // event or action; call update() before relying on them.
    int x = 0, y = 0, width = 0, height = 0;
    int pid = 0;
    int focusHistoryId = -1; // 0 is the focused window
    bool floating = false, pinned = false, xwayland = false;
    bool maximized = false, fullscreen = false;
    bool urgent = false;

    bool parked() const { return workspaceName == "special:bubble"; }
    bool peeked() const { return workspaceName == "special:desktop-peek"; } // tucked away by "show desktop"
    bool onAgentSpace() const { return workspaceId >= kAgentSpaceFirst && workspaceId <= kAgentSpaceLast; }
    bool operator==(const HyprWindow&) const = default;
};

struct WorkspaceInfo {
    int id = 0;
    std::string name, monitor;
    int windows = 0;
    bool focused = false; // on the focused monitor
    bool visible = false; // on any monitor
    bool urgent = false;
    bool operator==(const WorkspaceInfo&) const = default;
};

struct HyprMonitor {
    int id = 0;
    std::string name;
    int x = 0, y = 0, width = 0, height = 0; // physical pixels before rotation
    double scale = 1;
    int transform = 0;
    bool focused = false;
    int activeWorkspace = 0;
    std::string specialWorkspace; // "" when none is open
    bool operator==(const HyprMonitor&) const = default;
};

enum class SnapZone {
    Left, Right, TopLeft, TopRight, BottomLeft, BottomRight, Center,
    Maximize, // Hyprland's own maximized state: leaves out what panels reserve as exclusive zone
    Restore,  // from maximized to the previous place, otherwise to the one before the first snap
};

struct Insets {
    int left = 0, top = 0, right = 0, bottom = 0;
};

class HyprlandService final : public Service {
public:
    struct Options {
        std::string runtimeDir; // default: $XDG_RUNTIME_DIR
        std::string signature;  // default: $HYPRLAND_INSTANCE_SIGNATURE
    };
    using Reply = std::function<void(bool ok, const std::string& reply)>;

    HyprlandService();
    explicit HyprlandService(Options options);
    ~HyprlandService() override;

    const char* name() const override { return "hyprland"; }
    int fd() const override { return reactor_.fd(); }
    void dispatch() override { reactor_.dispatch(); }

    // False when no Hyprland is reachable. `changed` follows once the first state is complete.
    bool start();
    bool connected() const { return events_.connected(); }
    bool ready() const { return ready_; }

    Signal<> changed;                                                      // any state below
    Signal<const std::string&, const std::string&> event;                  // every raw event: name, data
    Signal<const std::string&> actionFailed;                               // Hyprland rejected a command

    // Always 1–5, also while empty
    const std::array<WorkspaceInfo, kUserWorkspaces>& userWorkspaces() const { return user_; }
    // Only those that exist right now
    const std::vector<WorkspaceInfo>& agentSpaces() const { return agents_; }
    int focusedWorkspace() const { return focusedWorkspace_; }
    const std::vector<HyprMonitor>& monitors() const { return monitors_; }
    const std::vector<HyprWindow>& windows() const { return windows_; }
    const HyprWindow* window(std::string_view address) const;
    std::vector<const HyprWindow*> windowsOn(int workspace) const;
    // Null while nothing is focused, or only a parked or tucked-away window is
    const HyprWindow* activeWindow() const;
    std::vector<const HyprWindow*> bubbleWindows() const;
    bool workspaceHasWindows() const; // the focused one; drives bar auto-hide
    const std::string& layout() const { return layout_; }
    bool luaConfig() const { return lua_; }

    // Reads everything again; `changed` follows if something did
    void update() { refreshSoon(); }

    // What an always-visible bar takes from each edge. Snapping to halves, quarters and the center
    // leaves it free.
    void setReserved(Insets insets) { reserved_ = insets; }

    // Actions. An empty address means the active window. They return false when there is nothing to
    // act on; what Hyprland itself rejects is reported through actionFailed.
    bool focusWorkspace(int workspace);
    bool focusWindow(std::string_view address); // brings parked windows back as mini-windows
    bool closeWindow(std::string_view address = {});
    bool moveWindowToWorkspace(std::string_view address, int workspace); // without following it
    bool snapWindow(SnapZone zone, std::string_view address = {});
    bool snapWindow(std::string_view zone); // "left", "top-right", "maximize", "restore", …
    bool toggleShowDesktop();
    bool toggleFloating(std::string_view address = {});
    bool cycleWindowWidth(std::string_view address = {});
    bool parkToBubble(std::string_view address = {});
    bool unparkBubble(std::string_view address, bool floating = true);
    bool popLastBubble();
    bool bringToCurrentSpace(std::string_view address); // from an Agent Space, as a mini-window
    bool summonFloating(std::string_view address);      // over the current work; keeps a floating size
    // Aero Peek: ghosts other windows on the active workspace and raises `address` without changing focus.
    // An empty address peeks the desktop (ghosts all windows on the active workspace).
    bool peekWindow(std::string_view address = {});
    // Restores ghosted windows; `keepTop` skips reverting floating z-order when committing a click.
    bool endPeek(bool keepTop = false);
    void setLayout(const std::string& layout);          // "scrolling", "dwindle" or "monocle"
    void cycleLayout();

    // Starts an app with its first window tiled or as a mini-window. Fits DesktopAppsService::ruleLauncher.
    bool launch(const DesktopApp& app, const std::vector<std::string>& argv, LaunchMode mode);

    // Raw access. `request` is what hyprctl would send, e.g. "j/clients".
    void request(const std::string& request, Reply reply);
    void dispatchLua(const std::string& expression, Reply reply = {});

private:
    struct Exchange;
    struct PendingFloat {
        std::vector<std::string> classes;
        int64_t until;
    };

    std::string socketPath(const char* file) const;
    void onEvent(std::string_view line);
    void refreshSoon(); // everything
    void refreshSoon(uint8_t what);
    void refresh();
    // False when one of the answers makes no sense
    bool applyState(const std::string& clients, const std::string& workspaces, const std::string& monitors);
    void rebuildWorkspaces();
    void notifySoon();
    void scheduleReconnect();
    HyprWindow* find(std::string_view address);
    const HyprWindow* target(std::string_view address) const;
    void windowLua(const std::string& address, const std::string& steps);
    std::string miniSteps() const;

    Options options_;
    Reactor reactor_;
    UnixSocket events_{reactor_};
    LineBuffer lines_;
    std::map<uint64_t, std::unique_ptr<Exchange>> exchanges_;
    uint64_t lastExchange_ = 0;

    bool ready_ = false, lua_ = true;
    bool refreshing_ = false, dirty_ = false;
    Reactor::Id refreshTimer_ = 0, notifyTimer_ = 0, reconnectTimer_ = 0;
    int reconnectDelay_ = 250;

    std::vector<HyprWindow> windows_;
    std::vector<HyprMonitor> monitors_;
    std::vector<WorkspaceInfo> all_;
    std::array<WorkspaceInfo, kUserWorkspaces> user_{};
    std::vector<WorkspaceInfo> agents_;
    int focusedWorkspace_ = 0;
    std::string active_; // address
    std::string lastBubbled_;
    std::string layout_ = "scrolling";
    Insets reserved_;
    std::vector<PendingFloat> pendingFloats_;
};

} // namespace os_services
