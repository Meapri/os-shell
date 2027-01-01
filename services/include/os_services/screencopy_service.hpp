// Screen pictures: single shots, and the live preview of an Agent Space for the Agent Hub.
//
// Outputs use zwlr_screencopy_manager_v1. That protocol only sees what is on screen, and Agent Spaces
// 90–99 normally are not, so workspaces and windows go through ext_image_copy_capture_v1 with
// Hyprland's workspace source.
//
// Nothing runs while nothing is asked for: the Wayland connection itself exists only during a
// capture or while the preview is visible.
#pragma once

#include "os_services/service.hpp"
#include "os_services/wayland_connection.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ext_foreign_toplevel_handle_v1;
struct ext_foreign_toplevel_image_capture_source_manager_v1;
struct ext_foreign_toplevel_list_v1;
struct ext_image_copy_capture_manager_v1;
struct ext_workspace_group_handle_v1;
struct ext_workspace_handle_v1;
struct ext_workspace_manager_v1;
struct hyprland_workspace_image_capture_source_manager_v1;
struct wl_output;
struct wl_shm;
struct zwlr_screencopy_manager_v1;

namespace os_services {

struct CaptureTarget {
    enum class Kind { Output, Region, Workspace, Window } kind = Kind::Output;
    std::string output;            // name such as "eDP-1"; "" for the first one
    int x = 0, y = 0, width = 0, height = 0; // Region, in logical pixels of the output
    int workspace = 0;             // Workspace, also while it is hidden
    bool withDesktop = false;      // Workspace: with wallpaper and panels instead of transparency
    std::string window;            // Window: HyprWindow::stableId
    bool cursor = false;

    static CaptureTarget ofOutput(std::string name = {}) {
        CaptureTarget target;
        target.output = std::move(name);
        return target;
    }
    static CaptureTarget ofRegion(std::string name, int x, int y, int width, int height) {
        CaptureTarget target = ofOutput(std::move(name));
        target.kind = Kind::Region;
        target.x = x;
        target.y = y;
        target.width = width;
        target.height = height;
        return target;
    }
    static CaptureTarget ofWorkspace(int id, bool withDesktop = false) {
        CaptureTarget target;
        target.kind = Kind::Workspace;
        target.workspace = id;
        target.withDesktop = withDesktop;
        return target;
    }
    static CaptureTarget ofWindow(std::string stableId) {
        CaptureTarget target;
        target.kind = Kind::Window;
        target.window = std::move(stableId);
        return target;
    }
    bool operator==(const CaptureTarget&) const = default;
};

class ScreencopyService final : public Service {
public:
    // `image` is null when the capture failed; `error` says why
    using Reply = std::function<void(ImagePtr image, const std::string& error)>;

    explicit ScreencopyService(std::string display = {}); // default: $WAYLAND_DISPLAY
    ~ScreencopyService() override;

    const char* name() const override { return "screencopy"; }
    int fd() const override { return reactor_.fd(); }
    void dispatch() override { reactor_.dispatch(); }

    // One picture in full size, or shrunk to fit into maxWidth x maxHeight. Ask for as many as you
    // like: only a few are taken at a time, each in a buffer as large as its source.
    // Hyprland never draws a window that lies outside its screen, such as one scrolled out of view in
    // the scrolling layout: that fails with "timed out" after a second and a half.
    void capture(const CaptureTarget& target, Reply reply, int maxWidth = 0, int maxHeight = 0);

    // Live preview. Frames are requested only while it is visible, one at a time, and previewFrame
    // only brings pictures that differ. Hyprland waits for a change on outputs and windows but not on
    // workspaces, where a still picture is therefore checked just twice a second.
    void setPreview(const CaptureTarget& target, int maxWidth, int maxHeight, int maxFps = 15);
    void setPreviewVisible(bool visible);
    bool previewVisible() const { return visible_; }
    Signal<ImagePtr> previewFrame;
    Signal<const std::string&> previewFailed;

    // Frames requested from the compositor since the start, for tests and diagnostics
    uint64_t framesRequested() const { return framesRequested_; }
    uint64_t framesReceived() const { return framesReceived_; }
    bool connected() const { return bool(wayland_); }

private:
    struct Capture;
    struct Listeners;
    struct Output {
        uint32_t global;
        wl_output* proxy;
        std::string name;
    };
    struct Workspace {
        ext_workspace_handle_v1* proxy;
        std::string name;
        ScreencopyService* self;
    };
    struct Window {
        ext_foreign_toplevel_handle_v1* proxy;
        std::string identifier;
        ScreencopyService* self;
    };

    bool ensureConnected();
    void disconnectIfIdle();
    void teardown(const std::string& reason);
    void add(std::unique_ptr<Capture> capture);
    void startWaiting();
    void start(Capture& capture);
    void arm(Capture& capture, int ms, const char* error);
    Capture* find(uint64_t serial);
    std::string begin(Capture& capture); // returns an error, or ""
    void allocateAndCopy(Capture& capture);
    void nextFrame(Capture& capture);
    void frameReady(Capture& capture);
    void frameFailed(Capture& capture, const std::string& error, bool retry);
    void finish(Capture& capture, ImagePtr image, const std::string& error);
    void stopPreview();
    void startPreview();

    std::string display_;
    Reactor reactor_;
    WaylandConnection wayland_{reactor_};
    bool ready_ = false;
    wl_shm* shm_ = nullptr;
    zwlr_screencopy_manager_v1* screencopy_ = nullptr;
    ext_image_copy_capture_manager_v1* copyCapture_ = nullptr;
    ext_foreign_toplevel_image_capture_source_manager_v1* windowSource_ = nullptr;
    hyprland_workspace_image_capture_source_manager_v1* workspaceSource_ = nullptr;
    ext_foreign_toplevel_list_v1* windowList_ = nullptr;
    ext_workspace_manager_v1* workspaceManager_ = nullptr;
    std::vector<Output> outputs_;
    std::vector<std::unique_ptr<Workspace>> workspaces_;
    std::vector<std::unique_ptr<Window>> windows_;
    std::vector<ext_workspace_group_handle_v1*> groups_;

    std::vector<std::unique_ptr<Capture>> captures_;
    CaptureTarget previewTarget_;
    bool hasPreview_ = false, visible_ = false;
    int previewWidth_ = 0, previewHeight_ = 0, previewInterval_ = 66;
    Reactor::Id previewTimer_ = 0, idleTimer_ = 0, queueTimer_ = 0;
    uint64_t framesRequested_ = 0, framesReceived_ = 0;
};

} // namespace os_services
