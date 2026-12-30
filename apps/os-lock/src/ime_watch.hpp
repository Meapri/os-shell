#pragma once

#include "UiUiLinux/EventLoop.h"
#include "os_services/service.hpp"

#include <memory>
#include <string>

namespace os_lock {

// Which language hanul-ime writes in, from the program itself: SystemControlService would keep a helper process running for
// it. Nothing arrives while the mode stays as it is, and without hanul-ime there is nothing to wait for.
class ImeWatch {
public:
    enum class Mode { None, Hangul, Latin };

    explicit ImeWatch(uiui::wayland::EventLoop &loop) : loop_(loop) {}
    ~ImeWatch();
    ImeWatch(const ImeWatch &) = delete;
    ImeWatch &operator=(const ImeWatch &) = delete;

    void start(const std::string &socketPath);
    static std::string defaultSocket();
    Mode mode() const { return mode_; }
    os_services::Signal<> changed;

private:
    void read();
    void close();
    void setMode(Mode mode);

    uiui::wayland::EventLoop &loop_;
    std::unique_ptr<uiui::wayland::EventLoop::Watch> watch_;
    std::string line_;
    int fd_ = -1;
    Mode mode_ = Mode::None;
};

} // namespace os_lock
