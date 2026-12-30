// os-shell-ctl <command> [args...]   sends one command to the running shell.
//
// Prints what the shell answers. Exit status: 0 ok, 1 the shell refused, 2 wrong usage, 3 no answer.
#include "os_shell/core/ipc_protocol.hpp"

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>

using namespace os_shell::core;

namespace {

constexpr int kTimeoutMs = 2000;

int fail(int status, const char *format, const char *detail = "") {
    std::fprintf(stderr, format, detail);
    std::fputc('\n', stderr);
    return status;
}

int usage(FILE *out) {
    std::fputs("usage: os-shell-ctl <command> [args...]\n\ncommands:\n", out);
    for (const auto &command : kIpcCommands) {
        std::fprintf(out, "  %.*s", int(command.name.size()), command.name.data());
        if (!command.usage.empty()) std::fprintf(out, " %.*s", int(command.usage.size()), command.usage.data());
        std::fputc('\n', out);
    }
    return out == stdout ? 0 : 2;
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) return usage(stderr);
    const std::string_view first = argv[1];
    if (first == "-h" || first == "--help" || first == "help") return usage(stdout);

    std::string request;
    for (int index = 1; index < argc; ++index) {
        const std::string_view word = argv[index];
        if (word.empty() || word.find_first_of(" \t\r\n") != word.npos) {
            return fail(2, "os-shell-ctl: arguments cannot be empty or contain blanks: \"%s\"", argv[index]);
        }
        if (index > 1) request += ' ';
        request += word;
    }
    request += '\n';
    if (request.size() > kMaxIpcRequest) return fail(2, "os-shell-ctl: the request is too long");

    const std::string path = ipcSocketPath();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof(address.sun_path)) {
        return fail(3, "os-shell-ctl: no usable socket path (is XDG_RUNTIME_DIR set?) %s", path.c_str());
    }
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);

    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    // Also bounds connect while the shell's backlog is full
    const timeval limit{kTimeoutMs / 1000, 0};
    if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit)) != 0 ||
        connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0) {
        return fail(3, "os-shell-ctl: the shell is not running (%s)", std::strerror(errno));
    }
    if (send(fd, request.data(), request.size(), MSG_NOSIGNAL) != ssize_t(request.size())) {
        return fail(3, "os-shell-ctl: %s", std::strerror(errno));
    }

    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(kTimeoutMs);
    std::string response;
    while (response.find('\n') == std::string::npos) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        pollfd ready{fd, POLLIN, 0};
        const int count = left > 0 ? poll(&ready, 1, int(left)) : 0;
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return fail(3, "os-shell-ctl: the shell did not answer in time");
        char buffer[4096];
        const ssize_t size = recv(fd, buffer, sizeof(buffer), 0);
        if (size < 0 && errno == EINTR) continue;
        if (size <= 0) return fail(3, "os-shell-ctl: the shell closed the connection");
        response.append(buffer, size_t(size));
    }
    response.erase(response.find('\n'));

    if (response == "ok") {
        std::puts("ok");
        return 0;
    }
    if (response.starts_with("ok ")) {
        std::puts(response.c_str() + 3);
        return 0;
    }
    std::fprintf(stderr, "%s\n", response.c_str());
    return 1;
}
