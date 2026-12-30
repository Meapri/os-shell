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

int printResponse(std::string_view response) {
    if (response == "ok") {
        std::puts("ok");
        return 0;
    }
    if (response.starts_with("ok ")) {
        const std::string_view body = response.substr(3);
        std::fwrite(body.data(), 1, body.size(), stdout);
        std::fputc('\n', stdout);
        return 0;
    }
    std::fwrite(response.data(), 1, response.size(), stderr);
    std::fputc('\n', stderr);
    return 1;
}

bool fillSocketAddress(sockaddr_un &address) {
    address = {};
    address.sun_family = AF_UNIX;
    if (const char *path = std::getenv("OS_SHELL_SOCKET"); path && *path) {
        const size_t len = std::strlen(path);
        if (len >= sizeof(address.sun_path)) return false;
        std::memcpy(address.sun_path, path, len + 1);
        return true;
    }
    if (const char *runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime) {
        static constexpr char kSuffix[] = "/os-shell.sock";
        const size_t len = std::strlen(runtime);
        if (len + sizeof(kSuffix) > sizeof(address.sun_path)) return false;
        std::memcpy(address.sun_path, runtime, len);
        std::memcpy(address.sun_path + len, kSuffix, sizeof(kSuffix));
        return true;
    }
    return false;
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) return usage(stderr);
    const std::string_view first = argv[1];
    if (first == "-h" || first == "--help" || first == "help") return usage(stdout);

    char request[kMaxIpcRequest + 1];
    size_t reqLen = 0;
    for (int index = 1; index < argc; ++index) {
        const std::string_view word = argv[index];
        if (word.empty() || word.find_first_of(" \t\r\n") != word.npos) {
            return fail(2, "os-shell-ctl: arguments cannot be empty or contain blanks: \"%s\"", argv[index]);
        }
        const size_t need = (index > 1 ? 1 : 0) + word.size();
        if (reqLen + need + 1 > kMaxIpcRequest) return fail(2, "os-shell-ctl: the request is too long");
        if (index > 1) request[reqLen++] = ' ';
        std::memcpy(request + reqLen, word.data(), word.size());
        reqLen += word.size();
    }
    request[reqLen++] = '\n';

    sockaddr_un address;
    if (!fillSocketAddress(address)) {
        return fail(3, "os-shell-ctl: no usable socket path (is XDG_RUNTIME_DIR set?)");
    }

    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    // Bounds connect and the first recv without needing poll() + steady_clock on the common path
    const timeval limit{kTimeoutMs / 1000, 0};
    if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit)) != 0 ||
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit)) != 0 ||
        connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) != 0) {
        return fail(3, "os-shell-ctl: the shell is not running (%s)", std::strerror(errno));
    }
    if (send(fd, request, reqLen, MSG_NOSIGNAL) != ssize_t(reqLen)) {
        return fail(3, "os-shell-ctl: %s", std::strerror(errno));
    }

    char buffer[4096];
    ssize_t firstRead = 0;
    do {
        firstRead = recv(fd, buffer, sizeof(buffer), 0);
    } while (firstRead < 0 && errno == EINTR);
    if (firstRead < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        return fail(3, "os-shell-ctl: the shell did not answer in time");
    }
    if (firstRead <= 0) {
        return fail(3, "os-shell-ctl: the shell closed the connection");
    }
    if (const void *nl = std::memchr(buffer, '\n', size_t(firstRead))) {
        return printResponse(std::string_view(buffer, size_t(static_cast<const char *>(nl) - buffer)));
    }

    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::milliseconds(kTimeoutMs);
    std::string response(buffer, size_t(firstRead));
    while (response.find('\n') == std::string::npos) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        pollfd ready{fd, POLLIN, 0};
        const int count = left > 0 ? poll(&ready, 1, int(left)) : 0;
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return fail(3, "os-shell-ctl: the shell did not answer in time");
        const ssize_t size = recv(fd, buffer, sizeof(buffer), 0);
        if (size < 0 && errno == EINTR) continue;
        if (size <= 0) return fail(3, "os-shell-ctl: the shell closed the connection");
        response.append(buffer, size_t(size));
    }
    response.erase(response.find('\n'));
    return printResponse(response);
}
