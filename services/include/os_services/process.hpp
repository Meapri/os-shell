// Child processes without blocking: pidfds for exits, pipes for output.
#pragma once

#include "os_services/reactor.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace os_services {

// Splits a byte stream into lines. Keeps an unfinished line until the rest arrives.
class LineBuffer {
public:
    // Returns false once a single line exceeds the limit
    bool append(std::string_view data, const std::function<void(std::string_view line)>& onLine);
    void clear() { pending_.clear(); }
    size_t pending() const { return pending_.size(); }

    size_t limit = 32u << 20;

private:
    std::string pending_;
};

struct ProcessResult {
    int exitCode = -1; // 128 + signal when killed
    bool started = false;
    bool timedOut = false;
    std::string out;
    std::string err;

    bool ok() const { return started && !timedOut && exitCode == 0; }
};

struct ProcessOptions {
    std::vector<std::string> env; // "KEY=value" on top of the current environment
    std::string cwd;
    int timeoutMs = 15000; // 0: no limit
};

class ProcessRunner {
public:
    using Id = uint64_t;
    using Done = std::function<void(const ProcessResult&)>;
    using Line = std::function<void(std::string_view)>;

    explicit ProcessRunner(Reactor& reactor) : reactor_(reactor) {}
    // Streams are stopped. One-shot commands may finish on their own, so an action such as a theme
    // switch is never cut in half.
    ~ProcessRunner();
    ProcessRunner(const ProcessRunner&) = delete;
    ProcessRunner& operator=(const ProcessRunner&) = delete;

    // Collects the output. `done` always runs, later and never from inside run().
    Id run(const std::vector<std::string>& argv, Done done = {}, const ProcessOptions& options = {});
    // Delivers stdout line by line for as long as the process lives. It never outlives this process, nor the thread
    // that started it, whichever way that ends.
    Id stream(const std::vector<std::string>& argv, Line onLine, Done onExit, const ProcessOptions& options = {});
    // Starts an application in its own session, with its output discarded
    bool detach(const std::vector<std::string>& argv, const ProcessOptions& options = {});
    // The same in a systemd scope of its own, so that the application is neither accounted to the unit this process
    // runs in nor shares its fate. Without systemd it is a plain detach(). False when there is no such program.
    bool detachScoped(const std::vector<std::string>& argv, const ProcessOptions& options = {});
    // Forgets the callbacks and terminates the process, by force if it does not comply
    void kill(Id id);

private:
    struct Child;
    Id start(const std::vector<std::string>& argv, const ProcessOptions& options, std::shared_ptr<Child> child,
             bool detached);
    void readPipe(const std::shared_ptr<Child>& child, bool isError, int turns);
    void finish(const std::shared_ptr<Child>& child);
    void release(const std::shared_ptr<Child>& child);

    Reactor& reactor_;
    std::unordered_map<Id, std::shared_ptr<Child>> children_;
    Id last_ = 0;
};

} // namespace os_services
