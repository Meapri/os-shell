// The shell's control socket: a non-blocking UNIX stream server on the UiUi event loop. At rest it is one
// descriptor in the loop's epoll set and causes no wakeup.
#pragma once

#include "UiUiLinux/EventLoop.h"
#include "os_shell/core/ipc_protocol.hpp"

#include <sys/types.h>

#include <functional>
#include <list>
#include <memory>
#include <string>
#include <vector>

namespace os_shell::core {

struct IpcReply {
    bool ok = true;
    std::string text; // one line; what a failed command answers is the reason

    static IpcReply success(std::string text = {}) { return {true, std::move(text)}; }
    static IpcReply failure(std::string reason) { return {false, std::move(reason)}; }
};

class IpcServer {
public:
    // Called with the command and its arguments, never empty, after the command's name and number of
    // arguments were checked. The answer is sent before anything else on the loop runs.
    using Handler = std::function<IpcReply(const std::vector<std::string> &words)>;

    IpcServer(uiui::wayland::EventLoop &loop, Handler handler);
    ~IpcServer();
    IpcServer(const IpcServer &) = delete;
    IpcServer &operator=(const IpcServer &) = delete;

    // Listens at `path`, by default ipcSocketPath(). A socket that a crashed shell left behind is replaced;
    // one that still answers is not. False with the reason in `error`.
    bool start(std::string path = {}, std::string *error = nullptr);
    void stop();
    bool isListening() const { return listener_ >= 0; }
    const std::string &path() const { return path_; }

    // Checks and runs one request line, as if it had come through the socket. Returns the response line.
    std::string respond(std::string_view line);

private:
    struct Client {
        int fd = -1;
        std::string received;
        std::unique_ptr<uiui::wayland::EventLoop::Watch> watch;
        ~Client();
    };
    void accept();
    void read(Client &client, uint32_t ready);
    void drop(const Client &client);

    uiui::wayland::EventLoop &loop_;
    Handler handler_;
    std::string path_;
    int listener_ = -1;
    int spare_ = -1; // given up to take in a client when there is no other descriptor left
    ino_t inode_ = 0;
    std::unique_ptr<uiui::wayland::EventLoop::Watch> watch_;
    std::list<std::unique_ptr<Client>> clients_; // oldest first
};

} // namespace os_shell::core
