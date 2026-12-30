// The time of day, told once a minute.
#pragma once

#include "UiUiLinux/EventLoop.h"

#include <ctime>
#include <functional>
#include <memory>
#include <string>

namespace os_lock {

std::string koreanDate(const std::tm &time); // 12월 30일 수요일
std::string clockText(const std::tm &time);  // 9:41, on twelve hours as in the bar
std::time_t nextMinute(std::time_t now);
std::tm localTime(std::time_t now);

// Wakes the loop at the start of each minute and never in between. It counts on the wall clock instead of
// wayland::Timer's monotonic one, which stands still while the machine sleeps: the time would be wrong for up
// to a minute after opening the lid. Setting the clock also reports at once.
class MinuteClock {
public:
    MinuteClock(uiui::wayland::EventLoop &loop, std::function<void()> changed);
    ~MinuteClock();
    MinuteClock(const MinuteClock &) = delete;
    MinuteClock &operator=(const MinuteClock &) = delete;

private:
    void arm();

    int fd_ = -1;
    std::function<void()> changed_;
    std::unique_ptr<uiui::wayland::EventLoop::Watch> watch_;
};

} // namespace os_lock
