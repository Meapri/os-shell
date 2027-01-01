// Core contracts shared by every service.
//
// Threading: every service belongs to one thread, the one that runs the epoll loop. Callbacks run
// inside dispatch(). The only call that is safe from another thread is Reactor::post().
#pragma once

#include <algorithm>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace os_services {

// A pollable event source. fd() becomes readable (EPOLLIN) when there is work and stays the same
// for the lifetime of the service, also across reconnects. dispatch() never blocks.
class Service {
public:
    virtual ~Service() = default;
    virtual const char* name() const = 0;
    virtual int fd() const = 0;
    virtual void dispatch() = 0;
};

// Multicast callback. Listeners may connect and disconnect from within a callback. One that was disconnected is not
// called any more, not even by an emission that is under way: what it captured may be gone.
template <typename... Args>
class Signal {
public:
    using Handler = std::function<void(Args...)>;

    int connect(Handler handler) {
        handlers_.push_back({++lastId_, std::make_shared<Handler>(std::move(handler))});
        return lastId_;
    }
    void disconnect(int id) {
        handlers_.remove_if([id](const Entry& e) { return e.id == id; });
    }
    bool empty() const { return handlers_.empty(); }
    void emit(Args... args) const {
        if (handlers_.empty()) return;
        const std::vector<Entry> snapshot(handlers_.begin(), handlers_.end());
        for (const Entry& e : snapshot) {
            const bool connected = &e == &snapshot.front()
                || std::any_of(handlers_.begin(), handlers_.end(), [&e](const Entry& now) { return now.id == e.id; });
            if (connected) (*e.handler)(args...);
        }
    }

private:
    struct Entry {
        int id;
        std::shared_ptr<Handler> handler;
    };
    std::list<Entry> handlers_;
    int lastId_ = 0;
};

// 8-bit RGBA in memory order R,G,B,A. Rows are tightly packed (stride = width * 4).
struct RgbaImage {
    int width = 0;
    int height = 0;
    bool premultiplied = true;
    std::vector<uint8_t> pixels;

    bool empty() const { return pixels.empty(); }
    int stride() const { return width * 4; }
};

using ImagePtr = std::shared_ptr<const RgbaImage>;

enum class Alpha { Premultiplied, Straight };

// How a service that owns a well-known D-Bus name behaves.
enum class BusRole {
    ReadOnly,    // never requests or queues for a name; for tests and side-by-side runs
    ActiveShell, // owns the name, or waits in the bus queue until its current owner exits
};

} // namespace os_services
