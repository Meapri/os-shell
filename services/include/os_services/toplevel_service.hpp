// Every window on the desktop through zwlr_foreign_toplevel_manager_v1.
#pragma once

#include "os_services/service.hpp"
#include "os_services/wayland_connection.hpp"

#include <memory>
#include <string>
#include <vector>

struct hyprland_toplevel_mapping_manager_v1;
struct wl_seat;
struct zwlr_foreign_toplevel_manager_v1;

namespace os_services {

struct Toplevel {
    uint32_t id = 0; // stable while the window exists
    std::string title, appId;
    std::string address; // of the window in HyprlandService, "0x…"; "" on other compositors
    bool activated = false, minimized = false, maximized = false, fullscreen = false;
    uint32_t parent = 0; // id of the window a dialog belongs to
};

class ToplevelService final : public Service {
public:
    explicit ToplevelService(std::string display = {}); // default: $WAYLAND_DISPLAY
    ~ToplevelService() override;

    const char* name() const override { return "toplevel"; }
    int fd() const override { return reactor_.fd(); }
    void dispatch() override { reactor_.dispatch(); }

    // False without a compositor
    bool start();
    bool available() const { return manager_ != nullptr; }
    // The first complete list has arrived
    bool ready() const { return ready_; }

    Signal<> changed;
    Signal<const Toplevel&> opened;
    Signal<uint32_t> closed; // id

    std::vector<const Toplevel*> windows() const; // in the order they opened
    const Toplevel* window(uint32_t id) const;
    const Toplevel* byAddress(const std::string& address) const;
    const Toplevel* active() const;

    // They return false for an unknown id
    bool activate(uint32_t id);
    bool close(uint32_t id);
    // Hyprland has no minimized state: it reports the request to its config, where hmp.lua parks the
    // window in special:bubble. HyprlandService::parkToBubble() does the same directly.
    bool setMinimized(uint32_t id, bool minimized);
    bool setMaximized(uint32_t id, bool maximized);
    bool setFullscreen(uint32_t id, bool fullscreen);

private:
    struct Handle;
    struct Listeners;
    void teardown();
    void removeHandle(Handle* handle);
    void requestAddress(Handle* handle);
    void changedSoon();
    Handle* find(uint32_t id) const;

    std::string display_;
    Reactor reactor_;
    WaylandConnection wayland_{reactor_};
    zwlr_foreign_toplevel_manager_v1* manager_ = nullptr;
    hyprland_toplevel_mapping_manager_v1* mapping_ = nullptr;
    wl_seat* seat_ = nullptr;
    std::vector<std::unique_ptr<Handle>> handles_;
    uint32_t lastId_ = 0;
    bool ready_ = false;
    Reactor::Id changeTimer_ = 0;
};

} // namespace os_services
