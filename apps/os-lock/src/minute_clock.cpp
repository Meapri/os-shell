#include "minute_clock.hpp"

#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <system_error>

namespace os_lock {

std::string koreanDate(const std::tm &time) {
    static constexpr const char *kDays[] = {"일", "월", "화", "수", "목", "금", "토"};
    return std::to_string(time.tm_mon + 1) + "월 " + std::to_string(time.tm_mday) + "일 " + kDays[time.tm_wday] + "요일";
}

std::string clockText(const std::tm &time) {
    char text[16];
    std::snprintf(text, sizeof(text), "%d:%02d", (time.tm_hour + 11) % 12 + 1, time.tm_min);
    return text;
}

std::time_t nextMinute(std::time_t now) {
    return now - now % 60 + 60;
}

std::tm localTime(std::time_t now) {
    std::tm time{};
    localtime_r(&now, &time);
    return time;
}

MinuteClock::MinuteClock(uiui::wayland::EventLoop &loop, std::function<void()> changed)
    : fd_(timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK)), changed_(std::move(changed)) {
    if (fd_ < 0) throw std::system_error(errno, std::generic_category(), "timerfd_create");
    watch_ = loop.watch(fd_, EPOLLIN, [this](uint32_t) {
        uint64_t expirations = 0;
        // ECANCELED: the clock was set
        if (read(fd_, &expirations, sizeof(expirations)) < 0 && errno != ECANCELED) return;
        arm();
        changed_();
    });
    arm();
}

MinuteClock::~MinuteClock() {
    watch_.reset();
    close(fd_);
}

void MinuteClock::arm() {
    const itimerspec spec{.it_interval = {}, .it_value = {.tv_sec = nextMinute(std::time(nullptr)), .tv_nsec = 0}};
    timerfd_settime(fd_, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &spec, nullptr);
}

} // namespace os_lock
