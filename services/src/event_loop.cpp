#include "os_services/event_loop.hpp"

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <system_error>

namespace os_services {
namespace {

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

EventLoop::EventLoop() {
    epoll_ = epoll_create1(EPOLL_CLOEXEC);
    wake_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.ptr = nullptr;
    if (epoll_ < 0 || wake_ < 0 || epoll_ctl(epoll_, EPOLL_CTL_ADD, wake_, &ev) < 0)
        throw std::system_error(errno, std::generic_category(), "EventLoop");
}

EventLoop::~EventLoop() {
    close(wake_);
    close(epoll_);
}

bool EventLoop::add(Service& service) {
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.ptr = &service;
    if (epoll_ctl(epoll_, EPOLL_CTL_ADD, service.fd(), &ev) < 0) return false;
    services_.push_back(&service);
    return true;
}

void EventLoop::remove(Service& service) {
    const auto it = std::find(services_.begin(), services_.end(), &service);
    if (it == services_.end()) return;
    epoll_ctl(epoll_, EPOLL_CTL_DEL, service.fd(), nullptr);
    services_.erase(it);
}

int EventLoop::runOnce(int timeoutMs) {
    epoll_event events[16];
    const int n = epoll_wait(epoll_, events, 16, timeoutMs);
    if (n <= 0) return 0;
    wakeups_++;
    int dispatched = 0;
    for (int i = 0; i < n; i++) {
        auto* service = static_cast<Service*>(events[i].data.ptr);
        if (!service) {
            uint64_t count;
            [[maybe_unused]] const ssize_t r = read(wake_, &count, sizeof count);
            continue;
        }
        // An earlier service may have removed this one
        if (std::find(services_.begin(), services_.end(), service) == services_.end()) continue;
        byService_[service->name()]++;
        service->dispatch();
        dispatched++;
    }
    return dispatched;
}

void EventLoop::runFor(int milliseconds) {
    runUntil([] { return false; }, milliseconds);
}

bool EventLoop::runUntil(const std::function<bool()>& done, int timeoutMs) {
    const int64_t deadline = nowMs() + timeoutMs;
    while (!done()) {
        const int64_t left = deadline - nowMs();
        if (left <= 0) return false;
        runOnce(int(left));
    }
    return true;
}

void EventLoop::run() {
    stopped_ = false;
    while (!stopped_) runOnce(-1);
}

void EventLoop::stop() {
    stopped_ = true;
    const uint64_t one = 1;
    [[maybe_unused]] const ssize_t n = write(wake_, &one, sizeof one);
}

void EventLoop::resetCounters() {
    wakeups_ = 0;
    byService_.clear();
}

} // namespace os_services
