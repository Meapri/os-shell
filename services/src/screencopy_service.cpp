#include "os_services/screencopy_service.hpp"

#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "hyprland-workspace-image-capture-source-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"

#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace os_services {
namespace {

constexpr int kCaptureTimeoutMs = 4000;
constexpr int kWindowTimeoutMs = 1500; // drawn with the next frame or, outside the screen, never
constexpr int kEmptyTimeoutMs = 500;  // for a window without a size to get one
constexpr int kCapturesMax = 4;       // single shots at a time: each holds a picture in full size
constexpr int kStalledMs = 200;       // from then on one only waits and holds up nobody
constexpr int kStillFrames = 4;       // equal pictures before the preview slows down
constexpr int kStillIntervalMs = 500; // the slowest it gets
constexpr int kRetriesMax = 5;

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// Position of each channel in a pixel, as wl_shm formats name them from the high bits down
struct PixelLayout {
    int bytes;
    int bits; // per colour channel
    int red, green, blue, alpha; // shift; alpha -1 when there is none
};

bool pixelLayout(uint32_t format, PixelLayout& out) {
    switch (format) {
    case WL_SHM_FORMAT_ARGB8888: out = {4, 8, 16, 8, 0, 24}; return true;
    case WL_SHM_FORMAT_XRGB8888: out = {4, 8, 16, 8, 0, -1}; return true;
    case WL_SHM_FORMAT_ABGR8888: out = {4, 8, 0, 8, 16, 24}; return true;
    case WL_SHM_FORMAT_XBGR8888: out = {4, 8, 0, 8, 16, -1}; return true;
    case WL_SHM_FORMAT_RGBA8888: out = {4, 8, 24, 16, 8, 0}; return true;
    case WL_SHM_FORMAT_RGBX8888: out = {4, 8, 24, 16, 8, -1}; return true;
    case WL_SHM_FORMAT_BGRA8888: out = {4, 8, 8, 16, 24, 0}; return true;
    case WL_SHM_FORMAT_BGRX8888: out = {4, 8, 8, 16, 24, -1}; return true;
    case WL_SHM_FORMAT_XRGB2101010: out = {4, 10, 20, 10, 0, -1}; return true;
    case WL_SHM_FORMAT_XBGR2101010: out = {4, 10, 0, 10, 20, -1}; return true;
    case WL_SHM_FORMAT_ARGB2101010: out = {4, 10, 20, 10, 0, -1}; return true; // 2 bits of alpha: opaque
    case WL_SHM_FORMAT_ABGR2101010: out = {4, 10, 0, 10, 20, -1}; return true;
    case WL_SHM_FORMAT_RGB888: out = {3, 8, 16, 8, 0, -1}; return true;
    case WL_SHM_FORMAT_BGR888: out = {3, 8, 0, 8, 16, -1}; return true;
    default: return false;
    }
}

// Formats with alpha first: a workspace without its wallpaper is transparent
int formatRank(uint32_t format) {
    PixelLayout layout;
    if (!pixelLayout(format, layout)) return 0;
    return layout.alpha >= 0 ? 3 : layout.bits == 8 && layout.bytes == 4 ? 2 : 1;
}

// Averages the source pixels under each target pixel, which keeps text readable in small previews
ImagePtr convert(const uint8_t* source, int width, int height, int stride, uint32_t format, bool flipped, int maxWidth,
                 int maxHeight) {
    PixelLayout layout;
    if (!pixelLayout(format, layout)) return nullptr;
    double factor = 1;
    if (maxWidth > 0) factor = std::min(factor, double(maxWidth) / width);
    if (maxHeight > 0) factor = std::min(factor, double(maxHeight) / height);
    auto image = std::make_shared<RgbaImage>();
    image->width = std::max(1, int(width * factor + 0.5));
    image->height = std::max(1, int(height * factor + 0.5));
    image->premultiplied = true;
    image->pixels.resize(size_t(image->width) * size_t(image->height) * 4);
    const int down = layout.bits - 8;
    const uint32_t mask = (1u << layout.bits) - 1;
    uint8_t* out = image->pixels.data();
    for (int y = 0; y < image->height; y++) {
        const int y0 = int(int64_t(y) * height / image->height);
        const int y1 = std::max(y0 + 1, int(int64_t(y + 1) * height / image->height));
        for (int x = 0; x < image->width; x++, out += 4) {
            const int x0 = int(int64_t(x) * width / image->width);
            const int x1 = std::max(x0 + 1, int(int64_t(x + 1) * width / image->width));
            uint32_t r = 0, g = 0, b = 0, a = 0;
            for (int sy = y0; sy < y1; sy++) {
                const uint8_t* in = source + ptrdiff_t(flipped ? height - 1 - sy : sy) * stride + x0 * layout.bytes;
                for (int sx = x0; sx < x1; sx++, in += layout.bytes) {
                    uint32_t p = 0;
                    std::memcpy(&p, in, size_t(layout.bytes));
                    r += (p >> layout.red & mask) >> down;
                    g += (p >> layout.green & mask) >> down;
                    b += (p >> layout.blue & mask) >> down;
                    a += layout.alpha >= 0 ? p >> layout.alpha & 255 : 255;
                }
            }
            const uint32_t n = uint32_t((x1 - x0) * (y1 - y0));
            out[0] = uint8_t((r + n / 2) / n);
            out[1] = uint8_t((g + n / 2) / n);
            out[2] = uint8_t((b + n / 2) / n);
            out[3] = uint8_t((a + n / 2) / n);
        }
    }
    return image;
}

} // namespace

struct ScreencopyService::Capture {
    // A later capture may lie at the same address
    const uint64_t serial = [] {
        static uint64_t last = 0;
        return ++last;
    }();
    ScreencopyService* self;
    CaptureTarget target;
    Reply reply;
    int maxWidth = 0, maxHeight = 0;
    bool live = false;

    // One of the two protocols
    zwlr_screencopy_frame_v1* wlrFrame = nullptr;
    ext_image_capture_source_v1* source = nullptr;
    ext_image_copy_capture_session_v1* session = nullptr;
    ext_image_copy_capture_frame_v1* frame = nullptr;

    // What the compositor wants, and what the current buffer is
    int width = 0, height = 0, stride = 0;
    uint32_t format = 0;
    int formatScore = -1;
    bool constraintsStarted = false, constrained = false;
    wl_buffer* buffer = nullptr;
    uint8_t* memory = nullptr;
    size_t memorySize = 0;
    int bufferWidth = 0, bufferHeight = 0, bufferStride = 0;
    uint32_t bufferFormat = 0;

    bool started = false, waiting = false, flipped = false, received = false;
    bool lookedAgain = false, secondConnection = false;
    int retries = 0;
    ImagePtr shown;      // last picture of a live preview
    int unchanged = 0;   // how many times in a row it came again
    int64_t requestedAt = 0, startedAt = 0;
    Reactor::Id timeout = 0;

    ~Capture() {
        self->reactor_.cancel(timeout);
        dropFrame();
        if (session) ext_image_copy_capture_session_v1_destroy(session);
        if (source) ext_image_capture_source_v1_destroy(source);
        dropBuffer();
    }
    int timeoutMs() const { return target.kind == CaptureTarget::Kind::Window ? kWindowTimeoutMs : kCaptureTimeoutMs; }
    void dropFrame() {
        if (wlrFrame) zwlr_screencopy_frame_v1_destroy(wlrFrame);
        if (frame) ext_image_copy_capture_frame_v1_destroy(frame);
        wlrFrame = nullptr;
        frame = nullptr;
        waiting = false;
    }
    void dropBuffer() {
        if (buffer) wl_buffer_destroy(buffer);
        if (memory) munmap(memory, memorySize);
        buffer = nullptr;
        memory = nullptr;
    }
    bool ensureBuffer() {
        if (buffer && bufferWidth == width && bufferHeight == height && bufferStride == stride && bufferFormat == format)
            return true;
        dropBuffer();
        if (width <= 0 || height <= 0 || width > 32768 || height > 32768 || stride < width) return false;
        memorySize = size_t(stride) * size_t(height);
        if (memorySize > size_t(INT32_MAX)) return false;
        const int fd = memfd_create("os-services-capture", MFD_CLOEXEC | MFD_ALLOW_SEALING);
        if (fd < 0) return false;
        void* map = ftruncate(fd, off_t(memorySize)) == 0
            ? mmap(nullptr, memorySize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
        if (map == MAP_FAILED) {
            close(fd);
            return false;
        }
        memory = static_cast<uint8_t*>(map);
        wl_shm_pool* pool = wl_shm_create_pool(self->shm_, fd, int32_t(memorySize));
        buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride, format);
        wl_shm_pool_destroy(pool);
        close(fd);
        bufferWidth = width;
        bufferHeight = height;
        bufferStride = stride;
        bufferFormat = format;
        return true;
    }
};

struct ScreencopyService::Listeners {
    static ScreencopyService* service(void* d) { return static_cast<ScreencopyService*>(d); }
    static Capture& capture(void* d) { return *static_cast<Capture*>(d); }

    // ---- wlr-screencopy ----

    static void wlrBuffersKnown(Capture& c) {
        if (c.formatScore <= 0) c.self->frameFailed(c, "no usable pixel format", false);
        else c.self->allocateAndCopy(c);
    }

    static constexpr zwlr_screencopy_frame_v1_listener kWlrFrame{
        .buffer = [](void* d, zwlr_screencopy_frame_v1* frame, uint32_t format, uint32_t width, uint32_t height, uint32_t stride) {
            Capture& c = capture(d);
            if (formatRank(format) > c.formatScore) {
                c.formatScore = formatRank(format);
                c.format = format;
                c.width = int(width);
                c.height = int(height);
                c.stride = int(stride);
            }
            // Versions before 3 offer a single buffer and no buffer_done
            if (zwlr_screencopy_frame_v1_get_version(frame) < 3) wlrBuffersKnown(c);
        },
        .flags = [](void* d, zwlr_screencopy_frame_v1*, uint32_t flags) {
            capture(d).flipped = flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT;
        },
        .ready = [](void* d, zwlr_screencopy_frame_v1*, uint32_t, uint32_t, uint32_t) { capture(d).self->frameReady(capture(d)); },
        .failed = [](void* d, zwlr_screencopy_frame_v1*) {
            capture(d).self->frameFailed(capture(d), "the compositor refused the capture", true);
        },
        .damage = [](void*, zwlr_screencopy_frame_v1*, uint32_t, uint32_t, uint32_t, uint32_t) {},
        .linux_dmabuf = [](void*, zwlr_screencopy_frame_v1*, uint32_t, uint32_t, uint32_t) {},
        .buffer_done = [](void* d, zwlr_screencopy_frame_v1*) { wlrBuffersKnown(capture(d)); },
    };

    // ---- ext-image-copy-capture ----

    static void constraint(Capture& c) {
        if (c.constraintsStarted) return;
        c.constraintsStarted = true;
        c.formatScore = -1;
    }

    static constexpr ext_image_copy_capture_session_v1_listener kSession{
        .buffer_size = [](void* d, ext_image_copy_capture_session_v1*, uint32_t width, uint32_t height) {
            constraint(capture(d));
            capture(d).width = int(width);
            capture(d).height = int(height);
        },
        .shm_format = [](void* d, ext_image_copy_capture_session_v1*, uint32_t format) {
            Capture& c = capture(d);
            constraint(c);
            if (formatRank(format) <= c.formatScore) return;
            c.formatScore = formatRank(format);
            c.format = format;
        },
        .dmabuf_device = [](void*, ext_image_copy_capture_session_v1*, wl_array*) {},
        .dmabuf_format = [](void*, ext_image_copy_capture_session_v1*, uint32_t, wl_array*) {},
        .done = [](void* d, ext_image_copy_capture_session_v1*) {
            Capture& c = capture(d);
            c.constraintsStarted = false;
            PixelLayout layout{};
            if (c.formatScore <= 0 || !pixelLayout(c.format, layout)) {
                c.self->frameFailed(c, "no usable pixel format", false);
                return;
            }
            if (c.width <= 0 || c.height <= 0) {
                // A window that is only just opening. Another round follows when it has a size.
                c.constrained = false;
                if (!c.live) c.self->arm(c, kEmptyTimeoutMs, "the source is empty");
                return;
            }
            c.stride = c.width * layout.bytes;
            // Later rounds announce a new size. The frame in flight then fails and asks again.
            if (std::exchange(c.constrained, true)) return;
            if (!c.live) c.self->arm(c, c.timeoutMs(), "timed out");
            c.self->nextFrame(c);
        },
        .stopped = [](void* d, ext_image_copy_capture_session_v1*) {
            capture(d).self->frameFailed(capture(d), "the source is gone", false);
        },
    };

    static constexpr ext_image_copy_capture_frame_v1_listener kFrame{
        .transform = [](void*, ext_image_copy_capture_frame_v1*, uint32_t) {},
        .damage = [](void*, ext_image_copy_capture_frame_v1*, int32_t, int32_t, int32_t, int32_t) {},
        .presentation_time = [](void*, ext_image_copy_capture_frame_v1*, uint32_t, uint32_t, uint32_t) {},
        .ready = [](void* d, ext_image_copy_capture_frame_v1*) { capture(d).self->frameReady(capture(d)); },
        .failed = [](void* d, ext_image_copy_capture_frame_v1*, uint32_t reason) {
            capture(d).self->frameFailed(capture(d), "the compositor refused the capture",
                                         reason != EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED);
        },
    };

    // ---- What can be captured ----

    static constexpr wl_output_listener kOutput{
        .geometry = [](void*, wl_output*, int32_t, int32_t, int32_t, int32_t, int32_t, const char*, const char*, int32_t) {},
        .mode = [](void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {},
        .done = [](void*, wl_output*) {},
        .scale = [](void*, wl_output*, int32_t) {},
        .name = [](void* d, wl_output* proxy, const char* name) {
            for (Output& o : service(d)->outputs_)
                if (o.proxy == proxy) o.name = name;
        },
        .description = [](void*, wl_output*, const char*) {},
    };

    static constexpr ext_foreign_toplevel_handle_v1_listener kWindow{
        .closed = [](void* d, ext_foreign_toplevel_handle_v1* proxy) {
            auto& windows = static_cast<Window*>(d)->self->windows_;
            ext_foreign_toplevel_handle_v1_destroy(proxy);
            std::erase_if(windows, [d](const auto& w) { return w.get() == d; });
        },
        .done = [](void*, ext_foreign_toplevel_handle_v1*) {},
        .title = [](void*, ext_foreign_toplevel_handle_v1*, const char*) {},
        .app_id = [](void*, ext_foreign_toplevel_handle_v1*, const char*) {},
        .identifier = [](void* d, ext_foreign_toplevel_handle_v1*, const char* id) { static_cast<Window*>(d)->identifier = id; },
    };

    static constexpr ext_foreign_toplevel_list_v1_listener kWindowList{
        .toplevel = [](void* d, ext_foreign_toplevel_list_v1*, ext_foreign_toplevel_handle_v1* proxy) {
            auto window = std::make_unique<Window>(Window{proxy, "", service(d)});
            ext_foreign_toplevel_handle_v1_add_listener(proxy, &kWindow, window.get());
            service(d)->windows_.push_back(std::move(window));
        },
        .finished = [](void*, ext_foreign_toplevel_list_v1*) {},
    };

    static constexpr ext_workspace_handle_v1_listener kWorkspace{
        .id = [](void*, ext_workspace_handle_v1*, const char*) {},
        .name = [](void* d, ext_workspace_handle_v1*, const char* name) { static_cast<Workspace*>(d)->name = name; },
        .coordinates = [](void*, ext_workspace_handle_v1*, wl_array*) {},
        .state = [](void*, ext_workspace_handle_v1*, uint32_t) {},
        .capabilities = [](void*, ext_workspace_handle_v1*, uint32_t) {},
        .removed = [](void* d, ext_workspace_handle_v1* proxy) {
            ScreencopyService* self = static_cast<Workspace*>(d)->self;
            const std::string name = static_cast<Workspace*>(d)->name;
            ext_workspace_handle_v1_destroy(proxy);
            std::erase_if(self->workspaces_, [d](const auto& w) { return w.get() == d; });
            // The session would go on with empty pictures. Wait for the workspace to come back instead.
            if (self->previewTarget_.kind == CaptureTarget::Kind::Workspace
                && name == std::to_string(self->previewTarget_.workspace))
                self->reactor_.post([self] {
                    self->stopPreview();
                    self->startPreview();
                });
        },
    };

    static constexpr ext_workspace_group_handle_v1_listener kGroup{
        .capabilities = [](void*, ext_workspace_group_handle_v1*, uint32_t) {},
        .output_enter = [](void*, ext_workspace_group_handle_v1*, wl_output*) {},
        .output_leave = [](void*, ext_workspace_group_handle_v1*, wl_output*) {},
        .workspace_enter = [](void*, ext_workspace_group_handle_v1*, ext_workspace_handle_v1*) {},
        .workspace_leave = [](void*, ext_workspace_group_handle_v1*, ext_workspace_handle_v1*) {},
        .removed = [](void* d, ext_workspace_group_handle_v1* proxy) {
            std::erase(service(d)->groups_, proxy);
            ext_workspace_group_handle_v1_destroy(proxy);
        },
    };

    static constexpr ext_workspace_manager_v1_listener kWorkspaceManager{
        .workspace_group = [](void* d, ext_workspace_manager_v1*, ext_workspace_group_handle_v1* group) {
            ext_workspace_group_handle_v1_add_listener(group, &kGroup, d);
            service(d)->groups_.push_back(group);
        },
        .workspace = [](void* d, ext_workspace_manager_v1*, ext_workspace_handle_v1* proxy) {
            auto workspace = std::make_unique<Workspace>(Workspace{proxy, "", service(d)});
            ext_workspace_handle_v1_add_listener(proxy, &kWorkspace, workspace.get());
            service(d)->workspaces_.push_back(std::move(workspace));
        },
        .done = [](void* d, ext_workspace_manager_v1*) {
            // The Agent Space the preview waits for may exist now
            if (service(d)->ready_) service(d)->startPreview();
        },
        .finished = [](void* d, ext_workspace_manager_v1* proxy) {
            ext_workspace_manager_v1_destroy(proxy);
            service(d)->workspaceManager_ = nullptr;
        },
    };
};

ScreencopyService::ScreencopyService(std::string display) : display_(std::move(display)) {
    wayland_.onGlobal = [this](const WaylandConnection::Global& g) {
        const auto bind = [&](auto*& slot, const wl_interface& interface, uint32_t version) {
            if (slot || g.interface != interface.name) return false;
            slot = static_cast<std::remove_reference_t<decltype(slot)>>(wayland_.bind(g, &interface, version));
            return true;
        };
        if (bind(shm_, wl_shm_interface, 1) || bind(screencopy_, zwlr_screencopy_manager_v1_interface, 3)
            || bind(copyCapture_, ext_image_copy_capture_manager_v1_interface, 1)
            || bind(windowSource_, ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1)
            || bind(workspaceSource_, hyprland_workspace_image_capture_source_manager_v1_interface, 1))
            return;
        if (bind(windowList_, ext_foreign_toplevel_list_v1_interface, 1)) {
            ext_foreign_toplevel_list_v1_add_listener(windowList_, &Listeners::kWindowList, this);
        } else if (bind(workspaceManager_, ext_workspace_manager_v1_interface, 1)) {
            ext_workspace_manager_v1_add_listener(workspaceManager_, &Listeners::kWorkspaceManager, this);
        } else if (g.interface == wl_output_interface.name) {
            auto* output = static_cast<wl_output*>(wayland_.bind(g, &wl_output_interface, 4));
            outputs_.push_back({g.name, output, ""});
            wl_output_add_listener(output, &Listeners::kOutput, this);
        }
    };
    wayland_.onGlobalRemoved = [this](uint32_t name) {
        std::erase_if(outputs_, [name](const Output& o) {
            if (o.global != name) return false;
            wl_output_destroy(o.proxy);
            return true;
        });
    };
    wayland_.onDisconnected = [this] {
        const bool wasLive = hasPreview_ && visible_;
        // Hyprland breaks the connection when it is asked for a window that has closed this moment. The
        // others get a second chance on a new one, where that window is no longer listed.
        std::vector<std::unique_ptr<Capture>> again;
        for (const auto& c : captures_) {
            if (c->live || c->secondConnection) continue;
            auto copy = std::make_unique<Capture>();
            copy->self = this;
            copy->target = c->target;
            copy->reply = std::move(c->reply);
            c->reply = {};
            copy->maxWidth = c->maxWidth;
            copy->maxHeight = c->maxHeight;
            copy->secondConnection = true;
            again.push_back(std::move(copy));
        }
        teardown("the connection to the compositor broke");
        const bool resumed = !again.empty() && ensureConnected(); // the preview then starts by itself
        for (auto& capture : again) add(std::move(capture));
        if (wasLive && !resumed) previewFailed.emit("the connection to the compositor broke");
    };
}

ScreencopyService::~ScreencopyService() {
    for (const auto& capture : captures_) capture->reply = {};
    teardown("");
}

bool ScreencopyService::ensureConnected() {
    reactor_.cancel(idleTimer_);
    idleTimer_ = 0;
    if (wayland_) return true;
    if (!wayland_.connect(display_)) return false;
    // Globals first, then the names and lists that binding them brings
    wayland_.sync([this] {
        wayland_.sync([this] {
            ready_ = true;
            startWaiting();
            startPreview();
        });
    });
    return true;
}

// Kept for a moment, so several single shots in a row share one connection
void ScreencopyService::disconnectIfIdle() {
    if (!wayland_ || !captures_.empty() || visible_ || idleTimer_) return;
    idleTimer_ = reactor_.after(200, [this] {
        idleTimer_ = 0;
        if (captures_.empty() && !visible_) teardown("");
    });
}

void ScreencopyService::teardown(const std::string& reason) {
    auto lost = std::move(captures_);
    captures_.clear();
    std::vector<Reply> replies;
    for (const auto& capture : lost)
        if (capture->reply) replies.push_back(std::move(capture->reply));
    lost.clear(); // destroys their Wayland objects while the connection still exists
    reactor_.cancel(previewTimer_);
    reactor_.cancel(idleTimer_);
    reactor_.cancel(queueTimer_);
    previewTimer_ = idleTimer_ = queueTimer_ = 0;
    ready_ = false;
    if (wayland_) {
        for (const auto& w : windows_) ext_foreign_toplevel_handle_v1_destroy(w->proxy);
        for (const auto& w : workspaces_) ext_workspace_handle_v1_destroy(w->proxy);
        for (auto* group : groups_) ext_workspace_group_handle_v1_destroy(group);
        for (const Output& o : outputs_) wl_output_destroy(o.proxy);
        if (windowList_) ext_foreign_toplevel_list_v1_destroy(windowList_);
        if (workspaceManager_) ext_workspace_manager_v1_destroy(workspaceManager_);
        if (workspaceSource_) hyprland_workspace_image_capture_source_manager_v1_destroy(workspaceSource_);
        if (windowSource_) ext_foreign_toplevel_image_capture_source_manager_v1_destroy(windowSource_);
        if (copyCapture_) ext_image_copy_capture_manager_v1_destroy(copyCapture_);
        if (screencopy_) zwlr_screencopy_manager_v1_destroy(screencopy_);
        if (shm_) wl_shm_destroy(shm_);
    }
    windows_.clear();
    workspaces_.clear();
    groups_.clear();
    outputs_.clear();
    windowList_ = nullptr;
    workspaceManager_ = nullptr;
    workspaceSource_ = nullptr;
    windowSource_ = nullptr;
    copyCapture_ = nullptr;
    screencopy_ = nullptr;
    shm_ = nullptr;
    wayland_.disconnect();
    for (const Reply& reply : replies) reply(nullptr, reason);
}

void ScreencopyService::capture(const CaptureTarget& target, Reply reply, int maxWidth, int maxHeight) {
    auto capture = std::make_unique<Capture>();
    Capture* c = capture.get();
    c->self = this;
    c->target = target;
    c->reply = std::move(reply);
    c->maxWidth = maxWidth;
    c->maxHeight = maxHeight;
    add(std::move(capture));
}

void ScreencopyService::add(std::unique_ptr<Capture> capture) {
    if (!ensureConnected()) {
        if (capture->reply) reactor_.post([reply = std::move(capture->reply)] { reply(nullptr, "no Wayland compositor"); });
        return;
    }
    arm(*capture, kCaptureTimeoutMs, "timed out"); // the connection may hang as well
    captures_.push_back(std::move(capture));
    if (ready_) reactor_.post([this] { startWaiting(); });
}

ScreencopyService::Capture* ScreencopyService::find(uint64_t serial) {
    const auto at = std::find_if(captures_.begin(), captures_.end(), [serial](const auto& c) { return c->serial == serial; });
    return at == captures_.end() ? nullptr : at->get();
}

void ScreencopyService::arm(Capture& c, int ms, const char* error) {
    reactor_.cancel(c.timeout);
    c.timeout = reactor_.after(ms, [this, &c, error] {
        c.timeout = 0;
        finish(c, nullptr, error);
    });
}

// As many single shots as may run at a time, oldest first. finish() comes back for the others.
void ScreencopyService::startWaiting() {
    if (!ready_) return;
    const int64_t time = nowMs();
    int running = 0;
    std::vector<uint64_t> next; // a reply may ask for more pictures, which wait for the next round
    for (const auto& c : captures_) {
        if (c->live) continue;
        if (c->started) {
            running += time - c->startedAt < kStalledMs;
        } else {
            next.push_back(c->serial);
            // Its time starts with the capture. The ones before it end by theirs.
            reactor_.cancel(c->timeout);
            c->timeout = 0;
        }
    }
    for (const uint64_t serial : next) {
        if (running >= kCapturesMax) {
            reactor_.cancel(queueTimer_);
            queueTimer_ = reactor_.after(kStalledMs, [this] {
                queueTimer_ = 0;
                startWaiting();
            });
            break;
        }
        Capture* c = find(serial);
        if (!c) continue;
        c->started = true;
        c->startedAt = time;
        arm(*c, c->timeoutMs(), "timed out");
        start(*c);
        if (find(serial)) running++;
    }
    wayland_.flush();
}

void ScreencopyService::start(Capture& c) {
    const std::string error = begin(c);
    if (error.empty()) return;
    // Hyprland's socket can tell about a window before its Wayland event has been read here
    const bool listed = c.target.kind == CaptureTarget::Kind::Window || c.target.kind == CaptureTarget::Kind::Workspace;
    if (!listed || std::exchange(c.lookedAgain, true)) {
        finish(c, nullptr, error);
        return;
    }
    wayland_.sync([this, serial = c.serial] {
        if (Capture* again = find(serial)) start(*again);
        wayland_.flush();
    });
}

std::string ScreencopyService::begin(Capture& c) {
    if (!shm_) return "the compositor has no shared memory";
    const CaptureTarget& t = c.target;
    if (t.kind == CaptureTarget::Kind::Output || t.kind == CaptureTarget::Kind::Region) {
        if (!screencopy_) return "the compositor does not support wlr-screencopy";
        nextFrame(c);
        return "";
    }
    if (!copyCapture_) return "the compositor does not support image-copy-capture";
    if (t.kind == CaptureTarget::Kind::Workspace) {
        if (!workspaceSource_ || !workspaceManager_) return "the compositor cannot capture workspaces";
        const std::string name = std::to_string(t.workspace);
        const auto it = std::find_if(workspaces_.begin(), workspaces_.end(), [&name](const auto& w) { return w->name == name; });
        if (it == workspaces_.end()) return "no such workspace";
        c.source = hyprland_workspace_image_capture_source_manager_v1_create_source(
            workspaceSource_, (*it)->proxy,
            t.withDesktop ? HYPRLAND_WORKSPACE_IMAGE_CAPTURE_SOURCE_MANAGER_V1_CAPTURE_MODE_EVERYTHING
                          : HYPRLAND_WORKSPACE_IMAGE_CAPTURE_SOURCE_MANAGER_V1_CAPTURE_MODE_WINDOWS_ONLY);
    } else {
        if (!windowSource_ || !windowList_) return "the compositor cannot capture windows";
        const auto it = std::find_if(windows_.begin(), windows_.end(), [&t](const auto& w) { return w->identifier == t.window; });
        if (it == windows_.end()) return "no such window";
        c.source = ext_foreign_toplevel_image_capture_source_manager_v1_create_source(windowSource_, (*it)->proxy);
    }
    c.session = ext_image_copy_capture_manager_v1_create_session(
        copyCapture_, c.source, t.cursor ? EXT_IMAGE_COPY_CAPTURE_MANAGER_V1_OPTIONS_PAINT_CURSORS : 0);
    // The first frame follows once the session has told which buffer it wants
    ext_image_copy_capture_session_v1_add_listener(c.session, &Listeners::kSession, &c);
    return "";
}

void ScreencopyService::nextFrame(Capture& c) {
    c.dropFrame();
    c.requestedAt = nowMs();
    if (c.session) {
        if (!c.constrained) return; // without a size for now
        if (!c.ensureBuffer()) {
            frameFailed(c, "no memory for the picture", false);
            return;
        }
        c.frame = ext_image_copy_capture_session_v1_create_frame(c.session);
        ext_image_copy_capture_frame_v1_add_listener(c.frame, &Listeners::kFrame, &c);
        ext_image_copy_capture_frame_v1_attach_buffer(c.frame, c.buffer);
        ext_image_copy_capture_frame_v1_damage_buffer(c.frame, 0, 0, c.bufferWidth, c.bufferHeight);
        ext_image_copy_capture_frame_v1_capture(c.frame);
        c.waiting = true;
        framesRequested_++;
        wayland_.flush();
        return;
    }
    const CaptureTarget& t = c.target;
    const auto output = std::find_if(outputs_.begin(), outputs_.end(),
                                     [&t](const Output& o) { return t.output.empty() || o.name == t.output; });
    if (output == outputs_.end()) {
        frameFailed(c, "no such output", false); // also when it went away between two tries
        return;
    }
    c.formatScore = -1;
    c.wlrFrame = t.kind == CaptureTarget::Kind::Region
        ? zwlr_screencopy_manager_v1_capture_output_region(screencopy_, t.cursor, output->proxy, t.x, t.y, t.width, t.height)
        : zwlr_screencopy_manager_v1_capture_output(screencopy_, t.cursor, output->proxy);
    zwlr_screencopy_frame_v1_add_listener(c.wlrFrame, &Listeners::kWlrFrame, &c);
    wayland_.flush();
}

void ScreencopyService::allocateAndCopy(Capture& c) {
    if (!c.ensureBuffer()) {
        frameFailed(c, "no memory for the picture", false);
        return;
    }
    // After the first picture, wait for the screen to change
    if (c.live && c.received && zwlr_screencopy_frame_v1_get_version(c.wlrFrame) >= 2)
        zwlr_screencopy_frame_v1_copy_with_damage(c.wlrFrame, c.buffer);
    else
        zwlr_screencopy_frame_v1_copy(c.wlrFrame, c.buffer);
    c.waiting = true;
    framesRequested_++;
    wayland_.flush();
}

void ScreencopyService::frameReady(Capture& c) {
    framesReceived_++;
    c.retries = 0;
    c.received = true;
    c.dropFrame();
    ImagePtr image = convert(c.memory, c.bufferWidth, c.bufferHeight, c.bufferStride, c.bufferFormat, c.flipped,
                             c.maxWidth, c.maxHeight);
    if (!c.live) {
        finish(c, std::move(image), "");
        return;
    }
    // Outputs and windows answer when something changed. For workspaces Hyprland draws one on every
    // request, so a picture that stands still is asked for less and less often.
    if (image && c.shown && image->pixels == c.shown->pixels) {
        c.unchanged++;
        image = nullptr;
    } else if (image) {
        c.unchanged = 0;
        c.shown = image;
    }
    const int slower = std::clamp(c.unchanged - kStillFrames, 0, 6);
    const int interval = std::max(previewInterval_, std::min(previewInterval_ << slower, kStillIntervalMs));
    // The next one no sooner than the frame rate allows
    const int wait = int(std::max<int64_t>(1, interval - (nowMs() - c.requestedAt)));
    reactor_.cancel(previewTimer_);
    previewTimer_ = reactor_.after(wait, [this, &c] {
        previewTimer_ = 0;
        nextFrame(c);
    });
    if (image) previewFrame.emit(std::move(image)); // may hide the preview, which frees `c`
}

void ScreencopyService::frameFailed(Capture& c, const std::string& error, bool retry) {
    c.dropFrame();
    if (retry && ++c.retries <= kRetriesMax) {
        // Mostly a size change that crossed our request
        reactor_.after(30 * c.retries, [this, serial = c.serial] {
            if (Capture* again = find(serial); again && !again->waiting) nextFrame(*again);
        });
        return;
    }
    // From the loop: this runs inside an event of an object that finish() destroys
    reactor_.post([this, serial = c.serial, error] {
        Capture* failed = find(serial);
        if (!failed) return;
        if (failed->live) {
            stopPreview();
            previewFailed.emit(error);
        } else {
            finish(*failed, nullptr, error);
        }
    });
}

void ScreencopyService::finish(Capture& c, ImagePtr image, const std::string& error) {
    const auto it = std::find_if(captures_.begin(), captures_.end(), [&c](const auto& x) { return x.get() == &c; });
    if (it == captures_.end()) return;
    std::unique_ptr<Capture> done = std::move(*it);
    captures_.erase(it);
    const Reply reply = std::move(done->reply);
    done.reset();
    wayland_.flush();
    if (std::any_of(captures_.begin(), captures_.end(), [](const auto& x) { return !x->live && !x->started; }))
        reactor_.post([this] { startWaiting(); });
    if (reply) reply(std::move(image), error);
    disconnectIfIdle();
}

// ---- Preview ----

void ScreencopyService::setPreview(const CaptureTarget& target, int maxWidth, int maxHeight, int maxFps) {
    previewInterval_ = 1000 / std::clamp(maxFps, 1, 60);
    if (hasPreview_ && target == previewTarget_ && maxWidth == previewWidth_ && maxHeight == previewHeight_) return;
    stopPreview();
    previewTarget_ = target;
    previewWidth_ = maxWidth;
    previewHeight_ = maxHeight;
    hasPreview_ = true;
    startPreview();
}

void ScreencopyService::setPreviewVisible(bool visible) {
    if (visible_ == visible) return;
    visible_ = visible;
    if (visible) {
        startPreview();
    } else {
        stopPreview();
        disconnectIfIdle();
    }
}

void ScreencopyService::stopPreview() {
    reactor_.cancel(previewTimer_);
    previewTimer_ = 0;
    std::erase_if(captures_, [](const auto& c) { return c->live; });
    wayland_.flush();
}

void ScreencopyService::startPreview() {
    if (!hasPreview_ || !visible_) return;
    if (!ensureConnected()) {
        reactor_.post([this] { previewFailed.emit("no Wayland compositor"); });
        return;
    }
    if (!ready_ || std::any_of(captures_.begin(), captures_.end(), [](const auto& c) { return c->live; })) return;
    auto capture = std::make_unique<Capture>();
    Capture* c = capture.get();
    c->self = this;
    c->target = previewTarget_;
    c->maxWidth = previewWidth_;
    c->maxHeight = previewHeight_;
    c->live = c->started = true;
    captures_.push_back(std::move(capture));
    const std::string error = begin(*c);
    wayland_.flush();
    if (error.empty()) return;
    std::erase_if(captures_, [](const auto& x) { return x->live; });
    // A workspace that does not exist yet is picked up when it appears
    if (error != "no such workspace") reactor_.post([this, error] { previewFailed.emit(error); });
}

} // namespace os_services
