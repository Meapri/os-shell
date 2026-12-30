// Client for os-agentd: newline-delimited JSON over $XDG_RUNTIME_DIR/os-agentd.sock.
#pragma once

#include "os_services/json.hpp"
#include "os_services/process.hpp"
#include "os_services/reactor.hpp"
#include "os_services/service.hpp"
#include "os_services/unix_socket.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace os_services {

struct AgentTask {
    std::string id, prompt, engine, lane, model;
    std::string status; // "running", "done", "error" or "cancelled"
    std::string output; // everything streamed so far
    std::string finalText, error, sessionId, currentTool;
    std::vector<std::string> toolLog; // "name · detail"
    int64_t createdAtMs = 0, finishedAtMs = 0;
    bool outputTruncated = false; // only the end of a long answer; loadFull() gets the rest
    bool local = false;           // never reached the daemon

    bool running() const { return status == "running"; }
    std::string title() const; // first 120 characters of the prompt on one line
};

struct AgentStatus {
    std::string version, defaultEngine, configError;
    std::vector<std::string> availableEngines;
    int runningCount = 0;
};

struct AgentAsk {
    std::string prompt;
    std::string engine;    // "" for the default one
    bool deep = false;     // lane "deep" instead of "fast"
    std::string sessionId; // continues a conversation
    // What to share. The daemon captures it at the moment it gets the question, unless the text is
    // given here.
    bool includeWindow = false, includeSelection = false, includeClipboard = false, includeScreenshot = false;
    std::string selection, clipboard, screenshotPath;
};

class AgentService final : public Service {
public:
    explicit AgentService(std::string socketPath = {}); // default: the daemon of this session
    ~AgentService() override;

    const char* name() const override { return "agent"; }
    int fd() const override { return reactor_.fd(); }
    void dispatch() override { reactor_.dispatch(); }

    // Subscribes to every change. Reconnects on its own when the daemon (re)starts; while it is
    // down nothing is polled.
    void start();
    bool online() const { return online_; }

    Signal<> changed;                                                     // tasks, status or config
    Signal<const std::string&, const std::string&> delta;                 // task id, new text; at most 25 a second
    Signal<const AgentTask&> taskFinished;

    const std::vector<AgentTask>& tasks() const { return tasks_; } // newest first
    const AgentTask* task(const std::string& id) const;
    const AgentStatus& status() const { return status_; }
    const Json& config() const { return config_; }
    int runningCount() const { return status_.runningCount; }

    using Reply = std::function<void(bool ok, const Json& reply)>; // reply["error"] explains a failure
    // `done` gets the id of the new task. A failure also shows up as a task with `local` set.
    void ask(const AgentAsk& question, std::function<void(bool ok, const std::string& idOrError)> done = {});
    void cancel(const std::string& taskId, Reply reply = {});
    void loadFull(const std::string& taskId);
    void ping(Reply reply = {});
    void setDefaultEngine(const std::string& engine);
    void setConfig(Json patch, Reply reply = {});
    void auditTail(int lines, Reply reply);
    void request(Json message, Reply reply);

private:
    void connect();
    void retry();
    void onLine(std::string_view line);
    void onDisconnected();
    void onReply(std::string_view line);
    void failRequests();
    void applyConfig(const Json& config);
    void flushDeltas();
    void put(AgentTask task);
    static AgentTask parseTask(const Json& json);

    std::string path_;
    Reactor reactor_;
    DirWatcher files_{reactor_};
    UnixSocket events_{reactor_}, requests_{reactor_};
    LineBuffer eventLines_, replyLines_;
    bool online_ = false;
    int retries_ = 0;
    Reactor::Id retryTimer_ = 0, deltaTimer_ = 0;

    std::vector<AgentTask> tasks_;
    std::map<std::string, std::string> pendingDeltas_;
    AgentStatus status_;
    Json config_;

    struct Waiting {
        Reply reply;
        Reactor::Id timeout;
    };
    std::map<int64_t, Waiting> waiting_;
    int64_t lastRequest_ = 0;
};

} // namespace os_services
