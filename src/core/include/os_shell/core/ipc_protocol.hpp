// The wire format of $XDG_RUNTIME_DIR/os-shell.sock, shared by the server and os-shell-ctl.
//
//   request   command and arguments, separated by blanks, ended by a newline or by closing the write side
//   response  "ok\n", "ok <text>\n" or "error <reason>\n", after which the server closes the connection
//
// Header-only and free of everything but libc and libstdc++, so the command stays tiny.
#pragma once

#include <cstddef>
#include <cstdlib>
#include <string>
#include <string_view>

namespace os_shell::core {

inline constexpr std::size_t kMaxIpcRequest = 4096;

struct IpcCommand {
    std::string_view name;
    int minArgs = 0;
    int maxArgs = 0;
    std::string_view usage = {}; // of the arguments
};

// Everything the shell answers to. The last block is what inputs.lua's gestures send, and `syncWindows`,
// which tells the shell that windows moved without Hyprland announcing it (the end of a drag).
inline constexpr IpcCommand kIpcCommands[] = {
    {"toggleStartMenu"},
    {"toggleLauncher"},
    {"toggleAppDrawer"},
    {"toggleControlCenter"},
    {"toggleQuickAgent"},
    {"toggleAgentHub"},
    {"toggleSessionMenu"},
    {"toggleSettings"},
    {"openOverview", 0, 1, "[all]"},
    {"openSpatialRing", 2, 2, "<x> <y>"},
    {"setSnapPreview", 1, 1, "<zone>"},
    {"peekBar", 0, 1, "[ms]"},
    {"revealDesktop", 0, 1, "[prepare]"},
    {"concealDesktop"},
    {"toggleActiveFloat"},
    {"cycleWindowWidth"},
    {"parkActiveToBubble"},
    {"popLastBubble"},
    {"toggleShowDesktop"},
    {"volumeUp"},
    {"volumeDown"},
    {"volumeMute"},
    {"brightnessUp"},
    {"brightnessDown"},
    {"mediaToggle"},
    {"mediaNext"},
    {"mediaPrev"},
    {"status"},
    {"ping"},
    {"reloadTheme"},
    {"quit"},

    {"toggleExpose"},
    {"openAppDrawer"},
    {"closeAppDrawer"},
    {"syncWindows"},
};

inline const IpcCommand *findIpcCommand(std::string_view name) {
    for (const auto &command : kIpcCommands) {
        if (command.name == name) {
            return &command;
        }
    }
    return nullptr;
}

// $OS_SHELL_SOCKET, or os-shell.sock in the runtime directory. Empty without either.
inline std::string ipcSocketPath() {
    if (const char *path = std::getenv("OS_SHELL_SOCKET"); path && *path) {
        return path;
    }
    if (const char *runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime) {
        return std::string(runtime) + "/os-shell.sock";
    }
    return {};
}

} // namespace os_shell::core
