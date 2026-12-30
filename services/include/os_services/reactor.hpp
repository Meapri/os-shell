// A private epoll instance per service. An epoll fd is itself pollable, so a service can own any
// number of sockets, pipes, timers and inotify watches and still expose one stable fd.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace os_services {

class Reactor {
public:
    using Id = uint64_t; // 0 is never a valid id
    using FdHandler = std::function<void(uint32_t events)>;
    using Task = std::function<void()>;

    Reactor();
    ~Reactor();
    Reactor(const Reactor&) = delete;
    Reactor& operator=(const Reactor&) = delete;

    int fd() const { return epoll_; }
    void dispatch();

    // Does not take ownership of `fd`. Returns 0 when the fd cannot be polled. Call unwatch() before
    // closing the fd.
    Id watch(int fd, uint32_t events, FdHandler handler);
    void modify(Id id, uint32_t events);
    void unwatch(Id id);

    // One-shot timer
    Id after(int milliseconds, Task task);
    void cancel(Id id);

    // Runs the task in the next dispatch(). Safe from any thread.
    void post(Task task);

private:
    struct Watch {
        int fd;
        uint32_t events;
        std::shared_ptr<FdHandler> handler;
    };
    void armTimer();
    void runTimers();
    void runPosted();

    int epoll_ = -1;
    int timer_ = -1;
    int wake_ = -1;
    Id last_ = 2; // 1 and 2 are the timer and the wake-up fd
    std::unordered_map<Id, Watch> watches_;
    std::map<std::pair<int64_t, Id>, Task> timers_;
    std::unordered_map<Id, int64_t> deadlines_;
    int64_t armed_ = 0;
    std::mutex postMutex_;
    std::vector<Task> posted_;
};

// Watches directories with inotify, created on first use.
class DirWatcher {
public:
    // `name` is the entry inside the directory that changed
    using Handler = std::function<void(const std::string& name)>;

    explicit DirWatcher(Reactor& reactor) : reactor_(reactor) {}
    ~DirWatcher();
    DirWatcher(const DirWatcher&) = delete;
    DirWatcher& operator=(const DirWatcher&) = delete;

    // Reports entries that were created, replaced, finished writing or removed
    bool add(const std::string& directory, Handler handler);
    void clear();

private:
    void read();
    Reactor& reactor_;
    int fd_ = -1;
    Reactor::Id watch_ = 0;
    std::unordered_map<int, std::vector<std::shared_ptr<Handler>>> handlers_;
};

} // namespace os_services
