// A program whose output is read line by line while it runs, and that can be hung up on.
//
// os_services::ProcessRunner streams too, but it stops a program with a signal and goes on reading. That never stops
// one that pkexec has made root: this user may not signal it. Closing the pipe always reaches it.
#pragma once

#include "UiUiLinux/EventLoop.h"
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class LineProcess {
    public:
    using Line = std::function<void(std::string_view)>;
    using Exit = std::function<void(int code, const std::string &errors)>; // code 127 when it could not start

    LineProcess(uiui::wayland::EventLoop &loop, const std::vector<std::string> &argv, Line onLine, Exit onExit);
    // Hangs up. Never waits.
    ~LineProcess();
    LineProcess(const LineProcess &) = delete;
    LineProcess &operator=(const LineProcess &) = delete;

    // Asks it to end and stops listening. Neither callback runs any more.
    void hangUp();
    bool exited() const { return pidfd_ < 0; }

    private:
    void read();
    void readErrors();
    void reap();

    uiui::wayland::EventLoop &loop_;
    Line onLine_;
    Exit onExit_;
    std::string pending_, errors_;
    int pidfd_ = -1, out_ = -1, err_ = -1;
    std::unique_ptr<uiui::wayland::EventLoop::Watch> outWatch_, errWatch_, exitWatch_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
