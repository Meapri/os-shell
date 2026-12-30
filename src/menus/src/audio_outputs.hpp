// The sound outputs PipeWire offers, read when the control center unfolds their list and at no other time.
#pragma once

#include "model.hpp"
#include "os_services/process.hpp"

#include "UiUiLinux/EventLoop.h"

namespace os_shell::menus {

class AudioOutputs {
public:
    explicit AudioOutputs(uiui::wayland::EventLoop &loop);

    // `reply` runs later, with nothing when pactl is missing or does not answer. A newer read replaces it.
    void read(std::function<void(std::vector<DetailRow>)> reply);
    void select(const std::string &sink, std::function<void(bool ok)> reply);

private:
    os_services::Reactor reactor_;
    os_services::ProcessRunner processes_{reactor_};
    std::unique_ptr<uiui::wayland::EventLoop::Watch> watch_;
    unsigned generation_ = 0;
};

} // namespace os_shell::menus
