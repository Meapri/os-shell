// One settings window per session, reached through $XDG_RUNTIME_DIR/os-settings.sock.
//
// Protocol: one line in, one line back, then the connection closes.
//   show [section]   bring the window to the front, at that section      -> "ok"
//   quit             close it                                            -> "ok"
//   ping             -> "ok PID"
//   anything else    -> "error …"
#pragma once

#include "Options.h"
#include "os_services/reactor.hpp"
#include <sys/types.h>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

struct InstanceCommand {
    enum class Kind { Show, Quit, Ping };
    Kind kind = Kind::Show;
    std::optional<Section> section;

    bool operator==(const InstanceCommand &) const = default;
    static std::optional<InstanceCommand> parse(std::string_view line);
    std::string line() const; // without the newline
};

class SingleInstance {
    public:
    enum class Result {
        Primary,   // no other: this process listens now
        Delivered, // another one took the command
        Failed,    // neither; the app still works, without single-instance behavior
    };

    explicit SingleInstance(std::string path = {}); // default: the socket of this session
    ~SingleInstance();
    SingleInstance(const SingleInstance &) = delete;
    SingleInstance &operator=(const SingleInstance &) = delete;

    // Hands `command` to the running instance, or becomes it
    Result acquire(const InstanceCommand &command);

    // Primary only. Readable when a command waits.
    int fd() const { return reactor_.fd(); }
    void dispatch() { reactor_.dispatch(); }
    std::function<void(const InstanceCommand &)> onCommand;
    // Stops listening. Before a window takes itself apart, so that a launch in that moment opens the next one.
    void close();

    const std::string &path() const { return path_; }
    // One command to whoever listens on `path`. Nothing when nobody does or it is just leaving, "" when it hangs.
    static std::optional<std::string> send(const std::string &path, std::string_view line, int timeoutMs = 1500);

    private:
    struct Client {
        os_services::Reactor::Id watch = 0;
        std::string input;
    };

    bool listen();
    void accept();
    void read(int fd);
    void drop(int fd);

    std::string path_;
    os_services::Reactor reactor_;
    std::map<int, Client> clients_;
    int listener_ = -1;
    os_services::Reactor::Id listenerWatch_ = 0;
    dev_t device_ = 0; // of the socket, which may be another's by the time this one leaves
    ino_t inode_ = 0;
};
