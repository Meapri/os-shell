// What the commands of ipc_protocol.hpp do: ShellActions for panels, services for everything else.
//
//     ShellCommands commands(context.services, context.actions, {.quit = [&] { app.quit(); }});
//     IpcServer ipc(app.loop(), [&](const auto &words) { return commands.run(words); });
//     ipc.start();
#pragma once

#include "os_shell/core/ipc_server.hpp"
#include "os_shell/shell_context.hpp"

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace os_shell::core {

class ShellCommands {
public:
    struct Hooks {
        std::function<void()> quit = {};
        // After the services re-read the theme
        std::function<void()> reloadTheme = {};
        // Lets toggleAppDrawer and toggleExpose close what is open. Without it they only open.
        std::function<bool(PanelId)> isPanelOpen = {};
        // Reveals a hidden bar for this long
        std::function<void(std::chrono::milliseconds)> peekBar = {};
        // The desktop comes up as the lock screen goes. With `prepare` it only gets ready, below the lock, so that
        // everything is mapped and drawn when the lock opens.
        std::function<void(bool prepare)> revealDesktop = {};
        std::function<void()> concealDesktop = {};
    };

    // The services and actions are read when a command runs, so they may be filled in later. Both have to
    // outlive this object.
    ShellCommands(const ShellServices &services, const ShellActions &actions, Hooks hooks);
    ShellCommands(const ShellCommands &) = delete;
    ShellCommands &operator=(const ShellCommands &) = delete;

    IpcReply run(const std::vector<std::string> &words);
    // One line of JSON
    std::string status() const;

private:
    IpcReply togglePanel(PanelId panel);
    IpcReply window(bool accepted);
    IpcReply volume(double delta);
    IpcReply mute();
    IpcReply brightness(int percentagePoints);
    void showVolume();
    void showBrightness(double value);

    const ShellServices &services_;
    const ShellActions &actions_;
    Hooks hooks_;
    double pressedUntil_ = 0;
    double brightnessTarget_ = 0;
};

} // namespace os_shell::core
