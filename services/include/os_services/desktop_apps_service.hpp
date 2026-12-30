// Installed applications: index, Korean search, launch history, pinned apps, launching and icons.
#pragma once

#include "os_services/icon_resolver.hpp"
#include "os_services/process.hpp"
#include "os_services/reactor.hpp"
#include "os_services/service.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace os_services {

struct DesktopAction {
    std::string id, name, icon, exec;
};

struct DesktopApp {
    std::string id; // file name without .desktop, e.g. "org.kde.dolphin"
    std::string path;
    std::string name, genericName, comment; // in the user's language
    std::string unlocalizedName;
    std::string exec, icon, startupWmClass, workingDirectory;
    std::vector<std::string> categories, keywords;
    std::vector<DesktopAction> actions; // "New Window" and friends
    bool noDisplay = false;
    bool terminal = false;

    // Exec without field codes, ready to run
    std::vector<std::string> command() const;
};

struct AppMatch {
    const DesktopApp* app;
    int score;
};

struct LaunchRecord {
    int count = 0;
    int64_t lastMs = 0;
};

enum class LaunchMode {
    Default,  // window rules decide
    Tiled,    // on the canvas
    Floating, // centered mini-window, 64% x 70% of the monitor
};

struct AppCategory {
    std::string id, label;
    std::vector<const DesktopApp*> apps;
};

class DesktopAppsService final : public Service {
public:
    struct Options {
        std::vector<std::string> applicationDirs; // default: every XDG data dir + /applications
        std::string locale;                       // default: LC_ALL, LC_MESSAGES, LANG
        std::string historyPath;                  // default: ~/.local/state/quickshell-launcher-history.json
        std::string pinnedPath;                   // default: ~/.local/state/os-shell-pinned.json
        std::string iconTheme;                    // default: the active one
        bool readOnly = false;                    // never writes history or pins
    };

    DesktopAppsService();
    explicit DesktopAppsService(Options options);
    ~DesktopAppsService() override;

    const char* name() const override { return "desktop-apps"; }
    int fd() const override { return reactor_.fd(); }
    void dispatch() override { reactor_.dispatch(); }

    // Scans now, and again whenever an application directory changes. `changed` follows each rescan;
    // DesktopApp pointers from before it are dangling then.
    void start();
    void rescan();
    Signal<> changed;
    Signal<> iconThemeChanged;

    // Visible apps, Hangul names first
    const std::vector<const DesktopApp*>& apps() const { return visible_; }
    const DesktopApp* byId(std::string_view id) const; // hidden ones too
    // The app a window belongs to, from its class / app_id
    const DesktopApp* forWindowClass(std::string_view appClass) const;

    std::vector<AppMatch> search(std::string_view query, size_t limit = 0) const;
    std::vector<AppCategory> categories() const; // Start menu tabs, "all" first

    const std::map<std::string, LaunchRecord>& history() const { return history_; }
    void remember(const std::string& id);
    double usageScore(const std::string& id) const;
    std::vector<const DesktopApp*> recent(size_t limit) const;
    std::vector<const DesktopApp*> pinned(size_t limit = 18) const; // pins, then frequent and common apps
    const std::vector<std::string>& pinnedIds() const { return pinnedIds_; }
    void setPinnedIds(std::vector<std::string> ids);
    void pin(const std::string& id);
    void unpin(const std::string& id);

    // Launches through `uwsm app --` and records it. Tiled and Floating need Hyprland, so they go
    // through this hook; connect it to HyprlandService::launch(). Without it they act like Default.
    using RuleLauncher = std::function<bool(const DesktopApp& app, const std::vector<std::string>& argv, LaunchMode mode)>;
    RuleLauncher ruleLauncher;
    bool launch(const DesktopApp& app, LaunchMode mode = LaunchMode::Default);
    bool launchAction(const DesktopApp& app, std::string_view actionId);
    static std::vector<std::string> launchArgv(const DesktopApp& app);

    IconResolver& icons() { return icons_; }
    ImagePtr icon(const DesktopApp& app, int size, Alpha alpha = Alpha::Premultiplied);

    static std::optional<DesktopApp> parse(std::string_view text, std::string id, std::string_view locale);
    static std::vector<std::string> parseExec(std::string_view exec, const DesktopApp* app = nullptr);

private:
    struct Indexed;
    int score(const Indexed& app, const std::vector<class TokenMatcher>& tokens) const;
    void loadHistory();
    void loadPinned();
    void scheduleRescan();

    Options options_;
    Reactor reactor_;
    DirWatcher watcher_{reactor_};
    ProcessRunner processes_{reactor_};
    IconResolver icons_;
    std::vector<std::unique_ptr<Indexed>> all_;
    std::vector<const DesktopApp*> visible_;
    std::map<std::string, LaunchRecord> history_;
    std::vector<std::string> pinnedIds_;
    bool hasPins_ = false;
    Reactor::Id rescanTimer_ = 0;
};

} // namespace os_services
