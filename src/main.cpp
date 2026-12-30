// os-shell   the desktop shell. os-shell-ctl sends it commands.
#include "daemon/shell.hpp"

#include <csignal>
#include <cstdio>
#include <string_view>

namespace {
constexpr const char *kUsage =
    "usage: os-shell [--readonly-bus] [--validate]\n\n"
    "  --readonly-bus  leaves the tray and the notifications to the shell that has them\n"
    "  --validate      checks the use of Vulkan (needs VK_LAYER_KHRONOS_validation)\n";
}

int main(int argc, char **argv) {
    os_shell::ShellOptions options;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        if (argument == "--readonly-bus") {
            options.readOnlyBus = true;
        } else if (argument == "--validate") {
            options.validates = true;
        } else {
            const bool asked = argument == "-h" || argument == "--help";
            std::fputs(kUsage, asked ? stdout : stderr);
            return asked ? 0 : 2;
        }
    }

    // Before the graphics driver starts its threads, which inherit this. Programs the shell starts do not.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGINT);
    sigprocmask(SIG_BLOCK, &signals, nullptr);
    std::signal(SIGPIPE, SIG_IGN);

    return os_shell::Shell(options).run();
}
