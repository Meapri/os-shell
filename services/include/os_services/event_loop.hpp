// Reference epoll host. The UiUi shell can use its own loop instead: add service.fd() for EPOLLIN
// and call service.dispatch() when it is readable.
#pragma once

#include "os_services/service.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace os_services {

class EventLoop {
public:
    EventLoop();
    ~EventLoop();
    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    bool add(Service& service);
    void remove(Service& service);

    // Waits for at most `timeoutMs` (-1: forever) and dispatches what is ready. Returns how many
    // services were dispatched.
    int runOnce(int timeoutMs = -1);
    void runFor(int milliseconds);
    // Returns true as soon as `done` is true, false on timeout
    bool runUntil(const std::function<bool()>& done, int timeoutMs);
    void run();
    void stop();

    uint64_t wakeups() const { return wakeups_; }
    const std::map<std::string, uint64_t>& wakeupsByService() const { return byService_; }
    void resetCounters();

private:
    int epoll_ = -1;
    int wake_ = -1;
    bool stopped_ = false;
    std::vector<Service*> services_;
    uint64_t wakeups_ = 0;
    std::map<std::string, uint64_t> byService_;
};

} // namespace os_services
