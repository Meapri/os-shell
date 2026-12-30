#include "os_services/reactor.hpp"

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstring>
#include <ctime>
#include <system_error>

namespace os_services {
namespace {

constexpr Reactor::Id kTimer = 1;
constexpr Reactor::Id kWake = 2;

int64_t nowNs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return int64_t(ts.tv_sec) * 1'000'000'000 + ts.tv_nsec;
}

int checked(int fd, const char* what) {
    if (fd < 0) throw std::system_error(errno, std::generic_category(), what);
    return fd;
}

void addToEpoll(int epoll, int fd, uint32_t events, Reactor::Id id) {
    epoll_event ev{};
    ev.events = events;
    ev.data.u64 = id;
    checked(epoll_ctl(epoll, EPOLL_CTL_ADD, fd, &ev), "epoll_ctl");
}

} // namespace

Reactor::Reactor() {
    epoll_ = checked(epoll_create1(EPOLL_CLOEXEC), "epoll_create1");
    timer_ = checked(timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC), "timerfd_create");
    wake_ = checked(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC), "eventfd");
    addToEpoll(epoll_, timer_, EPOLLIN, kTimer);
    addToEpoll(epoll_, wake_, EPOLLIN, kWake);
}

Reactor::~Reactor() {
    close(wake_);
    close(timer_);
    close(epoll_);
}

Reactor::Id Reactor::watch(int fd, uint32_t events, FdHandler handler) {
    const Id id = ++last_;
    epoll_event ev{};
    ev.events = events;
    ev.data.u64 = id;
    if (epoll_ctl(epoll_, EPOLL_CTL_ADD, fd, &ev) < 0) return 0;
    watches_[id] = {fd, events, std::make_shared<FdHandler>(std::move(handler))};
    return id;
}

void Reactor::modify(Id id, uint32_t events) {
    const auto it = watches_.find(id);
    if (it == watches_.end() || it->second.events == events) return;
    it->second.events = events;
    epoll_event ev{};
    ev.events = events;
    ev.data.u64 = id;
    epoll_ctl(epoll_, EPOLL_CTL_MOD, it->second.fd, &ev);
}

void Reactor::unwatch(Id id) {
    const auto it = watches_.find(id);
    if (it == watches_.end()) return;
    epoll_ctl(epoll_, EPOLL_CTL_DEL, it->second.fd, nullptr);
    watches_.erase(it);
}

Reactor::Id Reactor::after(int milliseconds, Task task) {
    const Id id = ++last_;
    const int64_t deadline = nowNs() + int64_t(std::max(milliseconds, 0)) * 1'000'000;
    timers_.emplace(std::pair{deadline, id}, std::move(task));
    deadlines_[id] = deadline;
    armTimer();
    return id;
}

void Reactor::cancel(Id id) {
    const auto it = deadlines_.find(id);
    if (it == deadlines_.end()) return;
    timers_.erase({it->second, id});
    deadlines_.erase(it);
    armTimer();
}

// The timerfd is armed only while a timer is pending, so an idle service has no periodic wake-ups.
void Reactor::armTimer() {
    const int64_t next = timers_.empty() ? 0 : timers_.begin()->first.first;
    if (next == armed_) return;
    armed_ = next;
    itimerspec spec{};
    spec.it_value.tv_sec = next / 1'000'000'000;
    spec.it_value.tv_nsec = next % 1'000'000'000;
    timerfd_settime(timer_, TFD_TIMER_ABSTIME, &spec, nullptr);
}

void Reactor::runTimers() {
    uint64_t expirations;
    [[maybe_unused]] const ssize_t n = read(timer_, &expirations, sizeof expirations);
    armed_ = 0;
    const int64_t now = nowNs();
    // Timers added by a task wait for the next round, even with a delay of 0
    std::vector<Id> due;
    for (const auto& [key, task] : timers_) {
        if (key.first > now) break;
        due.push_back(key.second);
    }
    for (const Id id : due) {
        const auto it = deadlines_.find(id);
        if (it == deadlines_.end()) continue; // cancelled by an earlier task
        const auto node = timers_.find({it->second, id});
        Task task = std::move(node->second);
        timers_.erase(node);
        deadlines_.erase(it);
        task();
    }
    armTimer();
}

void Reactor::post(Task task) {
    {
        const std::lock_guard lock(postMutex_);
        posted_.push_back(std::move(task));
    }
    const uint64_t one = 1;
    [[maybe_unused]] const ssize_t n = write(wake_, &one, sizeof one);
}

void Reactor::runPosted() {
    uint64_t count;
    [[maybe_unused]] const ssize_t n = read(wake_, &count, sizeof count);
    std::vector<Task> tasks;
    {
        const std::lock_guard lock(postMutex_);
        tasks.swap(posted_);
    }
    for (Task& task : tasks) task();
}

void Reactor::dispatch() {
    epoll_event events[32];
    const int n = epoll_wait(epoll_, events, 32, 0);
    for (int i = 0; i < n; i++) {
        const Id id = events[i].data.u64;
        if (id == kTimer) {
            runTimers();
        } else if (id == kWake) {
            runPosted();
        } else if (const auto it = watches_.find(id); it != watches_.end()) {
            const auto handler = it->second.handler; // may unwatch itself
            (*handler)(events[i].events);
        }
    }
}

DirWatcher::~DirWatcher() {
    clear();
}

void DirWatcher::clear() {
    if (fd_ < 0) return;
    reactor_.unwatch(watch_);
    close(fd_);
    fd_ = -1;
    handlers_.clear();
}

bool DirWatcher::add(const std::string& directory, Handler handler) {
    if (fd_ < 0) {
        fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (fd_ < 0) return false;
        watch_ = reactor_.watch(fd_, EPOLLIN, [this](uint32_t) { read(); });
    }
    const int wd = inotify_add_watch(fd_, directory.c_str(),
                                     IN_CREATE | IN_CLOSE_WRITE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE | IN_ONLYDIR);
    if (wd < 0) return false;
    handlers_[wd].push_back(std::make_shared<Handler>(std::move(handler)));
    return true;
}

void DirWatcher::read() {
    alignas(inotify_event) char buffer[16 * (sizeof(inotify_event) + NAME_MAX + 1)];
    const int fd = fd_;
    while (fd_ == fd) {
        const ssize_t n = ::read(fd, buffer, sizeof buffer);
        if (n <= 0) return;
        for (ssize_t at = 0; at < n && fd_ == fd;) {
            const auto* event = reinterpret_cast<const inotify_event*>(buffer + at);
            at += ssize_t(sizeof(inotify_event)) + event->len;
            const std::string name = event->len ? event->name : "";
            if (event->mask & IN_IGNORED) {
                handlers_.erase(event->wd);
                continue;
            }
            const auto it = handlers_.find(event->wd);
            if (it == handlers_.end()) continue;
            const auto handlers = it->second;
            for (const auto& handler : handlers) (*handler)(name);
        }
    }
}

} // namespace os_services
