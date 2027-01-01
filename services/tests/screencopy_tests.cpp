// ScreencopyService against a small compositor in this process, which can do what a real one does only
// when a window closes, resizes or opens at the wrong moment. No session is needed.
#include "check.hpp"
#include "os_services/event_loop.hpp"
#include "os_services/screencopy_service.hpp"

#include "ext-foreign-toplevel-list-v1-server-protocol.h"
#include "ext-image-capture-source-v1-server-protocol.h"
#include "ext-image-copy-capture-v1-server-protocol.h"
#include "wlr-screencopy-unstable-v1-server-protocol.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <wayland-server.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>

using namespace os_services;

namespace {

int64_t now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct FakeCompositor;
// How a window behaves, by its identifier
enum class Way {
    Normal,
    Gone,      // closes while it is captured
    Opening,   // has no size at first
    Empty,     // never has one
    DmabufOnly,
    Mute,      // never answers
    Closed,    // has just closed, which its client does not know yet
    Resizing,  // another size than it said, once
};
struct Session {
    FakeCompositor* self;
    wl_resource* resource;
    std::string window;
    int width = 40, height = 20;
    int tries = 0;
    wl_resource* frame = nullptr;
};
struct Frame {
    Session* session;
    FakeCompositor* self;
    wl_resource* resource;
    wl_resource* buffer = nullptr;
    wl_event_source* timer = nullptr;
};

struct FakeCompositor final : Service {
    Reactor reactor;
    wl_display* display = wl_display_create();
    check::TempDir dir;
    std::string socket = dir.path + "/wayland";
    std::map<std::string, Way> windows;
    std::vector<wl_resource*> lists;
    wl_global* output = nullptr;
    int answerAfter = 5;
    int sessions = 0, mostSessions = 0, frames = 0, duplicates = 0;

    const char* name() const override { return "compositor"; }
    int fd() const override { return wl_event_loop_get_fd(wl_display_get_event_loop(display)); }
    void dispatch() override {
        wl_event_loop_dispatch(wl_display_get_event_loop(display), 0);
        wl_display_flush_clients(display);
    }

    FakeCompositor() {
        const int listener = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        socket.copy(address.sun_path, sizeof address.sun_path - 1);
        CHECK(bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0 && listen(listener, 8) == 0);
        CHECK(wl_display_add_socket_fd(display, listener) == 0);
        wl_display_init_shm(display);
        global<&kCopyManager>(ext_image_copy_capture_manager_v1_interface);
        global<&kSourceManager>(ext_foreign_toplevel_image_capture_source_manager_v1_interface);
        wl_global_create(display, &ext_foreign_toplevel_list_v1_interface, 1, this, [](wl_client* client, void* d, uint32_t version, uint32_t id) {
            auto* self = static_cast<FakeCompositor*>(d);
            wl_resource* list = wl_resource_create(client, &ext_foreign_toplevel_list_v1_interface, int(version), id);
            wl_resource_set_implementation(list, &kList, self, [](wl_resource* r) {
                std::erase(static_cast<FakeCompositor*>(wl_resource_get_user_data(r))->lists, r);
            });
            self->lists.push_back(list);
            for (const auto& [window, way] : self->windows) self->announce(list, window);
        });
        global<&kScreencopy>(zwlr_screencopy_manager_v1_interface, 3);
        output = wl_global_create(display, &wl_output_interface, 4, this, [](wl_client* client, void*, uint32_t version, uint32_t id) {
            wl_resource* r = wl_resource_create(client, &wl_output_interface, int(version), id);
            static constexpr struct wl_output_interface kOutput{.release = destroy};
            wl_resource_set_implementation(r, &kOutput, nullptr, nullptr);
            wl_output_send_name(r, "T1");
            wl_output_send_done(r);
        });
    }
    ~FakeCompositor() override {
        wl_display_destroy_clients(display);
        wl_display_destroy(display);
    }

    void open(const std::string& window, Way way = Way::Normal) {
        windows[window] = way;
        for (wl_resource* list : lists) announce(list, window);
        wl_display_flush_clients(display);
    }

    template <const auto* kImplementation>
    void global(const wl_interface& interface, int version = 1) {
        static const wl_interface* type;
        type = &interface;
        wl_global_create(display, &interface, version, this, [](wl_client* client, void* d, uint32_t v, uint32_t id) {
            wl_resource_set_implementation(wl_resource_create(client, type, int(v), id), kImplementation, d, nullptr);
        });
    }
    static void destroy(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

    // ---- Windows ----

    static constexpr struct ext_foreign_toplevel_handle_v1_interface kHandle{.destroy = destroy};
    static constexpr struct ext_foreign_toplevel_list_v1_interface kList{.stop = [](wl_client*, wl_resource*) {}, .destroy = destroy};
    static void freeName(wl_resource* r) { delete static_cast<std::string*>(wl_resource_get_user_data(r)); }

    void announce(wl_resource* list, const std::string& window) {
        wl_resource* handle = wl_resource_create(wl_resource_get_client(list), &ext_foreign_toplevel_handle_v1_interface, 1, 0);
        wl_resource_set_implementation(handle, &kHandle, new std::string(window), freeName);
        ext_foreign_toplevel_list_v1_send_toplevel(list, handle);
        ext_foreign_toplevel_handle_v1_send_identifier(handle, window.c_str());
        ext_foreign_toplevel_handle_v1_send_done(handle);
    }

    static constexpr struct ext_image_capture_source_v1_interface kSource{.destroy = destroy};
    static constexpr struct ext_foreign_toplevel_image_capture_source_manager_v1_interface kSourceManager{
        .create_source = [](wl_client* client, wl_resource* manager, uint32_t id, wl_resource* handle) {
            auto& windows = static_cast<FakeCompositor*>(wl_resource_get_user_data(manager))->windows;
            const std::string& window = *static_cast<std::string*>(wl_resource_get_user_data(handle));
            if (windows[window] == Way::Closed) {
                windows.erase(window);
                wl_resource_post_error(manager, uint32_t(-1), "invalid foreign toplevel resource"); // as Hyprland does
                return;
            }
            wl_resource* source = wl_resource_create(client, &ext_image_capture_source_v1_interface, 1, id);
            wl_resource_set_implementation(source, &kSource,
                                           new std::string(*static_cast<std::string*>(wl_resource_get_user_data(handle))), freeName);
        },
        .destroy = destroy,
    };

    // ---- ext-image-copy-capture ----

    Way way(const Session& s) { return windows[s.window]; }

    static void constraints(Session& s, int width, int height) {
        s.width = width;
        s.height = height;
        if (s.self->way(s) != Way::DmabufOnly) ext_image_copy_capture_session_v1_send_shm_format(s.resource, WL_SHM_FORMAT_ARGB8888);
        ext_image_copy_capture_session_v1_send_buffer_size(s.resource, uint32_t(width), uint32_t(height));
        ext_image_copy_capture_session_v1_send_done(s.resource);
    }

    static int answer(void* d) {
        auto* f = static_cast<Frame*>(d);
        wl_event_source_remove(std::exchange(f->timer, nullptr));
        if (!f->session) return 0;
        Session& s = *f->session;
        s.tries++;
        if (s.self->way(s) == Way::Mute) return 0;
        if (s.self->way(s) == Way::Gone) {
            ext_image_copy_capture_frame_v1_send_failed(f->resource, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_STOPPED);
            ext_image_copy_capture_session_v1_send_stopped(s.resource);
            return 0;
        }
        if (s.self->way(s) == Way::Resizing && s.tries == 1) {
            ext_image_copy_capture_frame_v1_send_failed(f->resource, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
            constraints(s, 60, 30);
            return 0;
        }
        wl_shm_buffer* shm = wl_shm_buffer_get(f->buffer);
        if (!shm || wl_shm_buffer_get_width(shm) != s.width || wl_shm_buffer_get_height(shm) != s.height) {
            ext_image_copy_capture_frame_v1_send_failed(f->resource, EXT_IMAGE_COPY_CAPTURE_FRAME_V1_FAILURE_REASON_BUFFER_CONSTRAINTS);
            return 0;
        }
        wl_shm_buffer_begin_access(shm);
        std::fill_n(static_cast<uint32_t*>(wl_shm_buffer_get_data(shm)), s.width * s.height, 0xff336699u);
        wl_shm_buffer_end_access(shm);
        ext_image_copy_capture_frame_v1_send_ready(f->resource);
        return 0;
    }

    static constexpr struct ext_image_copy_capture_frame_v1_interface kFrame{
        .destroy = destroy,
        .attach_buffer = [](wl_client*, wl_resource* r, wl_resource* buffer) { static_cast<Frame*>(wl_resource_get_user_data(r))->buffer = buffer; },
        .damage_buffer = [](wl_client*, wl_resource*, int32_t, int32_t, int32_t, int32_t) {},
        .capture = [](wl_client*, wl_resource* r) {
            auto* f = static_cast<Frame*>(wl_resource_get_user_data(r));
            f->self->frames++;
            f->timer = wl_event_loop_add_timer(wl_display_get_event_loop(f->self->display), answer, f);
            wl_event_source_timer_update(f->timer, f->self->answerAfter);
        },
    };

    static constexpr struct ext_image_copy_capture_session_v1_interface kSession{
        .create_frame = [](wl_client* client, wl_resource* r, uint32_t id) {
            auto* s = static_cast<Session*>(wl_resource_get_user_data(r));
            if (s->frame) s->self->duplicates++;
            auto* f = new Frame{s, s->self, wl_resource_create(client, &ext_image_copy_capture_frame_v1_interface, 1, id)};
            s->frame = f->resource;
            wl_resource_set_implementation(f->resource, &kFrame, f, [](wl_resource* x) {
                auto* frame = static_cast<Frame*>(wl_resource_get_user_data(x));
                if (frame->timer) wl_event_source_remove(frame->timer);
                if (frame->session) frame->session->frame = nullptr;
                delete frame;
            });
        },
        .destroy = destroy,
    };

    static constexpr struct ext_image_copy_capture_manager_v1_interface kCopyManager{
        .create_session = [](wl_client* client, wl_resource* manager, uint32_t id, wl_resource* source, uint32_t) {
            auto* self = static_cast<FakeCompositor*>(wl_resource_get_user_data(manager));
            auto* s = new Session{self, wl_resource_create(client, &ext_image_copy_capture_session_v1_interface, 1, id),
                                  *static_cast<std::string*>(wl_resource_get_user_data(source))};
            wl_resource_set_implementation(s->resource, &kSession, s, [](wl_resource* r) {
                auto* session = static_cast<Session*>(wl_resource_get_user_data(r));
                session->self->sessions--;
                if (session->frame) static_cast<Frame*>(wl_resource_get_user_data(session->frame))->session = nullptr;
                delete session;
            });
            self->mostSessions = std::max(self->mostSessions, ++self->sessions);
            const bool sized = self->way(*s) != Way::Opening && self->way(*s) != Way::Empty;
            constraints(*s, sized ? 40 : 0, sized ? 20 : 0);
            if (self->way(*s) == Way::Opening)
                self->reactor.after(60, [self, s] { // the session is still there: its client waits for this
                    constraints(*s, 40, 20);
                    wl_display_flush_clients(self->display);
                });
        },
        .create_pointer_cursor_session = [](wl_client*, wl_resource*, uint32_t, wl_resource*, wl_resource*) {},
        .destroy = destroy,
    };

    // ---- wlr-screencopy: refuses, and the screen is unplugged meanwhile ----

    static constexpr struct zwlr_screencopy_frame_v1_interface kOutputFrame{
        .copy = [](wl_client*, wl_resource*, wl_resource*) {}, .destroy = destroy, .copy_with_damage = [](wl_client*, wl_resource*, wl_resource*) {}};
    static constexpr struct zwlr_screencopy_manager_v1_interface kScreencopy{
        .capture_output = [](wl_client* client, wl_resource* manager, uint32_t id, int32_t, wl_resource*) {
            auto* self = static_cast<FakeCompositor*>(wl_resource_get_user_data(manager));
            wl_resource* frame = wl_resource_create(client, &zwlr_screencopy_frame_v1_interface, 3, id);
            wl_resource_set_implementation(frame, &kOutputFrame, self, nullptr);
            self->frames++;
            zwlr_screencopy_frame_v1_send_failed(frame);
            if (self->output) wl_global_remove(std::exchange(self->output, nullptr)); // freed with the display
        },
        .capture_output_region = [](wl_client*, wl_resource*, uint32_t, int32_t, wl_resource*, int32_t, int32_t, int32_t, int32_t) {},
        .destroy = destroy,
    };
};

struct Timers final : Service { // the compositor's own
    Reactor& reactor;
    explicit Timers(Reactor& r) : reactor(r) {}
    const char* name() const override { return "timers"; }
    int fd() const override { return reactor.fd(); }
    void dispatch() override { reactor.dispatch(); }
};

int openFiles() {
    int n = 0;
    for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator("/proc/self/fd")) n++;
    return n;
}
int pictureMemory() {
    std::ifstream maps("/proc/self/maps");
    int n = 0;
    for (std::string line; std::getline(maps, line);) n += line.find("os-services-capture") != std::string::npos;
    return n;
}

struct Setup {
    FakeCompositor compositor;
    Timers timers{compositor.reactor};
    std::unique_ptr<ScreencopyService> service = std::make_unique<ScreencopyService>(compositor.socket);
    EventLoop loop;
    struct Answer {
        ImagePtr image;
        std::string error;
        int64_t at = 0;
        int times = 0;
    };
    std::map<std::string, Answer> answers;

    Setup() {
        loop.add(compositor);
        loop.add(timers);
        loop.add(*service);
    }
    void ask(const std::string& window) {
        service->capture(CaptureTarget::ofWindow(window), [this, window](ImagePtr image, const std::string& error) {
            Answer& a = answers[window];
            a = {std::move(image), error, now(), a.times + 1};
        });
    }
    bool answered(size_t n, int timeout = 3000) {
        return loop.runUntil([&] { return answers.size() >= n; }, timeout);
    }
    // Everything the captures held has been given back, here and in the compositor
    void checkNothingLeft() {
        CHECK(loop.runUntil([&] { return !service->connected(); }, 1000));
        loop.runFor(30);
        CHECK_EQ(compositor.sessions, 0);
        CHECK_EQ(pictureMemory(), 0);
        CHECK_EQ(compositor.duplicates, 0);
    }
};

} // namespace

TEST(screencopy_storm_takes_a_few_at_a_time) {
    Setup s;
    for (int i = 0; i < 24; i++) s.compositor.open("w" + std::to_string(i));
    s.ask("w0"); // the event loops open what they keep
    CHECK(s.answered(1));
    s.checkNothingLeft();
    const int files = openFiles();
    for (int round = 0; round < 3; round++) {
        s.answers.clear();
        for (int i = 0; i < 24; i++) s.ask("w" + std::to_string(i));
        CHECK(s.answered(24));
        for (const auto& [window, answer] : s.answers) {
            CHECK_EQ(answer.error, "");
            CHECK_EQ(answer.times, 1);
            CHECK(answer.image && answer.image->width == 40 && answer.image->pixels[0] == 0x33 && answer.image->pixels[3] == 255);
        }
    }
    CHECK(s.compositor.mostSessions >= 2);
    CHECK(s.compositor.mostSessions <= 4);
    CHECK_EQ(s.compositor.frames, 73);
    s.checkNothingLeft();
    CHECK_EQ(openFiles(), files);
}

// Hyprland never answers for a window outside its screen. Those must not hold up the others, whose own
// time begins when they are taken, not while they wait.
TEST(screencopy_windows_out_of_sight_hold_up_nobody) {
    Setup s;
    for (int i = 0; i < 12; i++) s.compositor.open("mute" + std::to_string(i), Way::Mute);
    for (int i = 0; i < 6; i++) s.compositor.open("seen" + std::to_string(i));
    const int64_t begin = now();
    for (int i = 0; i < 12; i++) s.ask("mute" + std::to_string(i));
    for (int i = 0; i < 6; i++) s.ask("seen" + std::to_string(i));
    CHECK(s.answered(18, 5000));
    for (int i = 0; i < 12; i++) CHECK_EQ(s.answers["mute" + std::to_string(i)].error, "timed out");
    for (int i = 0; i < 6; i++) {
        const auto& seen = s.answers["seen" + std::to_string(i)];
        CHECK(seen.image);
        CHECK(seen.at - begin < 1200);
    }
    CHECK(now() - begin < 3500);
    s.checkNothingLeft();
}

TEST(screencopy_windows_at_a_bad_moment) {
    Setup s;
    s.compositor.open("normal");
    s.compositor.open("gone", Way::Gone);
    s.compositor.open("opening", Way::Opening);
    s.compositor.open("empty", Way::Empty);
    s.compositor.open("dmabuf", Way::DmabufOnly);
    s.compositor.open("resizing", Way::Resizing);
    const int64_t begin = now();
    for (const char* window : {"gone", "opening", "empty", "dmabuf", "resizing", "normal", "nothing"}) s.ask(window);
    CHECK(s.answered(7));
    CHECK(now() - begin < 1500);
    for (const auto& [window, answer] : s.answers) CHECK_EQ(answer.times, 1);
    CHECK(s.answers["normal"].image);
    CHECK_EQ(s.answers["gone"].image, nullptr);
    CHECK(s.answers["opening"].image && s.answers["opening"].image->width == 40);
    CHECK_EQ(s.answers["empty"].error, "the source is empty");
    CHECK_EQ(s.answers["dmabuf"].error, "no usable pixel format");
    CHECK(s.answers["resizing"].image && s.answers["resizing"].image->width == 60);
    CHECK_EQ(s.answers["nothing"].error, "no such window");
    s.checkNothingLeft();
}

// Hyprland's event socket may tell about a window first
TEST(screencopy_window_that_only_just_opened) {
    Setup s;
    s.compositor.open("old");
    s.ask("old");
    CHECK(s.answered(1));
    s.ask("new");
    s.service->dispatch(); // looks for it
    s.compositor.open("new");
    CHECK(s.answered(2));
    CHECK_EQ(s.answers["new"].error, "");
    s.checkNothingLeft();
}

TEST(screencopy_screen_unplugged_between_two_tries) {
    Setup s;
    std::string failure;
    const int64_t begin = now();
    s.service->capture(CaptureTarget::ofOutput("T1"), [&](ImagePtr, const std::string& error) { failure = error; });
    CHECK(s.loop.runUntil([&] { return !failure.empty(); }, 5000));
    CHECK_EQ(failure, "no such output");
    CHECK(now() - begin < 1000);
    s.checkNothingLeft();
}

// Replies may ask for more, and a service that goes away answers nobody
TEST(screencopy_replies_and_the_end) {
    Setup s;
    for (int i = 0; i < 12; i++) s.compositor.open("w" + std::to_string(i));
    int chained = 0;
    std::function<void()> more = [&] {
        s.service->capture(CaptureTarget::ofWindow(chained % 2 ? "w1" : "nothing"), [&](ImagePtr, const std::string&) {
            if (++chained < 10) more();
        });
    };
    more();
    CHECK(s.loop.runUntil([&] { return chained == 10; }, 3000));
    s.compositor.answerAfter = 50;
    for (int i = 0; i < 12; i++) s.ask("w" + std::to_string(i));
    CHECK(s.loop.runUntil([&] { return s.compositor.sessions > 0 && s.compositor.frames > 5; }, 2000));
    s.loop.remove(*s.service);
    s.service.reset();
    s.loop.runFor(150);
    CHECK(s.answers.empty());
    CHECK_EQ(s.compositor.sessions, 0);
    CHECK_EQ(pictureMemory(), 0);
}

// Hyprland throws out a client that asks for a window which closed this moment. The others still get theirs.
TEST(screencopy_window_that_has_just_closed) {
    Setup s;
    for (int i = 0; i < 12; i++) s.compositor.open("w" + std::to_string(i), i == 5 ? Way::Closed : Way::Normal);
    for (int i = 0; i < 12; i++) s.ask("w" + std::to_string(i));
    CHECK(s.answered(12));
    for (const auto& [window, answer] : s.answers) {
        CHECK_EQ(answer.times, 1);
        CHECK_EQ(answer.error, window == "w5" ? "no such window" : "");
        CHECK_EQ(bool(answer.image), window != "w5");
    }
    s.checkNothingLeft();
}

// The compositor goes away in the middle: everybody hears about it, once
TEST(screencopy_connection_breaks) {
    Setup s;
    for (int i = 0; i < 12; i++) s.compositor.open("w" + std::to_string(i), Way::Mute);
    for (int i = 0; i < 12; i++) s.ask("w" + std::to_string(i));
    for (int times = 0; times < 2; times++) { // the first time they try again
        const int frames = s.compositor.frames;
        CHECK(s.loop.runUntil([&] { return s.compositor.frames > frames; }, 1000));
        CHECK(s.answers.empty());
        wl_display_destroy_clients(s.compositor.display);
    }
    CHECK(s.answered(12, 1000));
    for (const auto& [window, answer] : s.answers) {
        CHECK_EQ(answer.times, 1);
        CHECK(!answer.image && !answer.error.empty());
    }
    CHECK_EQ(pictureMemory(), 0);
    // And it works again afterwards
    s.compositor.open("back");
    s.answers.clear();
    s.ask("back");
    CHECK(s.answered(1));
    CHECK(s.answers["back"].image);
    s.checkNothingLeft();
}

int main(int argc, char** argv) { return check::runAll(argc, argv); }
