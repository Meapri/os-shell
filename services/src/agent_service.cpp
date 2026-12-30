#include "os_services/agent_service.hpp"

#include "os_services/hangul.hpp"
#include "os_services/paths.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>

namespace os_services {
namespace {

constexpr size_t kTasksMax = 30;
constexpr int kDeltaMs = 40;
constexpr int kReplyTimeoutMs = 10000;

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string oneLine(std::string_view text) {
    std::string out;
    for (const char c : trim(text)) {
        const bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
        if (!space) out += c;
        else if (!out.ends_with(' ')) out += ' ';
    }
    return out;
}

std::vector<std::string> strings(const Json& array) {
    std::vector<std::string> out;
    for (const Json& item : array.items())
        if (item.isString()) out.push_back(item.string());
    return out;
}

} // namespace

std::string AgentTask::title() const {
    const std::u32string text = utf8Decode(oneLine(prompt));
    return utf8Encode(std::u32string_view(text).substr(0, 120));
}

AgentService::AgentService(std::string socketPath) : path_(std::move(socketPath)) {
    if (path_.empty()) path_ = paths::runtimeDir() + "/os-agentd.sock";
    events_.onData = [this](std::string_view data) {
        if (!eventLines_.append(data, [this](std::string_view line) { onLine(line); }))
            reactor_.post([this] { events_.close(); onDisconnected(); });
    };
    events_.onClosed = [this] { onDisconnected(); };
    requests_.onData = [this](std::string_view data) {
        replyLines_.append(data, [this](std::string_view line) { onReply(line); });
    };
    requests_.onClosed = [this] {
        replyLines_.clear();
        failRequests();
    };
}

AgentService::~AgentService() = default;

void AgentService::start() {
    const std::filesystem::path path(path_);
    files_.add(path.parent_path(), [this, file = path.filename().string()](const std::string& name) {
        if (name != file || events_.connected()) return;
        retries_ = 0;
        retry();
    });
    connect();
}

void AgentService::connect() {
    if (events_.connected()) return;
    eventLines_.clear();
    if (!events_.connect(path_)) {
        // The socket file exists a moment before the daemon listens on it
        if (fileExists(path_)) retry();
        return;
    }
    events_.send("{\"op\":\"subscribe\"}\n");
}

// A few attempts after the socket appears or breaks. Then only its next appearance matters.
void AgentService::retry() {
    if (retries_ >= 7) return;
    reactor_.cancel(retryTimer_);
    retryTimer_ = reactor_.after(50 << retries_++, [this] { connect(); });
}

void AgentService::onDisconnected() {
    eventLines_.clear();
    flushDeltas();
    const bool was = online_;
    online_ = false;
    status_.runningCount = 0;
    // Its agents stop with it. If they did not, the next snapshot says so.
    for (AgentTask& task : tasks_) {
        if (!task.running()) continue;
        task.status = "error";
        task.error = "os-agentd 연결이 끊겨서 작업 상태를 알 수 없어요";
    }
    retry();
    if (was) changed.emit();
}

AgentTask AgentService::parseTask(const Json& j) {
    AgentTask t;
    t.id = j["id"].string();
    t.prompt = j["prompt"].string();
    t.engine = j["engine"].string();
    t.lane = j["lane"].string();
    t.model = j["model"].string();
    t.status = j["status"].string();
    t.output = j["output"].string();
    t.finalText = j["finalText"].string();
    t.error = j["error"].string();
    t.sessionId = j["sessionId"].string();
    t.currentTool = j["currentTool"].string();
    for (const Json& entry : j["toolLog"].items()) {
        const std::string name = oneLine(entry["name"].string()), detail = oneLine(entry["detail"].string());
        t.toolLog.push_back(name.empty() || detail.empty() ? name + detail : name + " · " + detail);
    }
    t.createdAtMs = j["createdAt"].integer();
    t.finishedAtMs = j["finishedAt"].integer();
    t.outputTruncated = j["outputTruncated"].boolean();
    return t;
}

const AgentTask* AgentService::task(const std::string& id) const {
    for (const AgentTask& t : tasks_)
        if (t.id == id) return &t;
    return nullptr;
}

void AgentService::put(AgentTask task) {
    const auto it = std::find_if(tasks_.begin(), tasks_.end(), [&task](const AgentTask& t) { return t.id == task.id; });
    if (it != tasks_.end()) *it = std::move(task);
    else tasks_.insert(tasks_.begin(), std::move(task));
    for (size_t i = tasks_.size(); i > kTasksMax; i--)
        if (!tasks_[i - 1].running()) tasks_.erase(tasks_.begin() + ptrdiff_t(i) - 1);
}

void AgentService::onLine(std::string_view line) {
    const auto json = Json::parse(line);
    if (!json) return;
    const Json& e = *json;
    const std::string kind = e["event"].string();
    if (kind == "snapshot") {
        online_ = true;
        retries_ = 0;
        pendingDeltas_.clear();
        // Questions that never reached the daemon exist only here
        std::erase_if(tasks_, [](const AgentTask& t) { return !t.local; });
        for (const Json& t : e["tasks"].items()) tasks_.push_back(parseTask(t));
        status_.runningCount = int(e["runningCount"].integer());
        applyConfig(e["config"]);
        changed.emit();
    } else if (kind == "task_update") {
        AgentTask next = parseTask(e["task"]);
        if (next.id.empty()) return;
        // Sent complete, so what still waits goes out now; afterwards it would be there twice
        flushDeltas();
        const AgentTask* before = task(next.id);
        const bool finished = !next.running() && (!before || before->running());
        const AgentTask copy = next;
        put(std::move(next));
        status_.runningCount = int(e["runningCount"].integer());
        changed.emit();
        if (finished) taskFinished.emit(copy);
    } else if (kind == "task_delta") {
        pendingDeltas_[e["taskId"].string()] += e["delta"].string();
        // Answers arrive in many tiny pieces
        if (!deltaTimer_) deltaTimer_ = reactor_.after(kDeltaMs, [this] {
            deltaTimer_ = 0;
            flushDeltas();
        });
    } else if (kind == "config_update") {
        applyConfig(e["config"]);
        changed.emit();
    }
}

void AgentService::flushDeltas() {
    const auto pending = std::move(pendingDeltas_);
    pendingDeltas_.clear();
    for (const auto& [id, text] : pending) {
        const auto it = std::find_if(tasks_.begin(), tasks_.end(), [&id = id](const AgentTask& t) { return t.id == id; });
        if (it == tasks_.end()) continue;
        it->output += text;
        delta.emit(id, text);
    }
}

void AgentService::applyConfig(const Json& config) {
    if (!config.isObject()) return;
    config_ = config;
    if (const std::string engine = config["defaultEngine"].string(); !engine.empty()) status_.defaultEngine = engine;
    ping(); // which of the engines are installed is only in its reply
}

// ---- Requests ----

void AgentService::request(Json message, Reply reply) {
    if (!requests_.connected()) {
        replyLines_.clear();
        requests_.connect(path_);
    }
    const int64_t id = ++lastRequest_;
    message.set("reqId", id);
    if (!requests_.connected()) {
        if (reply) reactor_.post([reply = std::move(reply)] {
            Json error = Json::object();
            error.set("ok", false).set("error", "os-agentd에 연결할 수 없어요");
            reply(false, error);
        });
        return;
    }
    const auto timeout = reactor_.after(kReplyTimeoutMs, [this, id] {
        const auto it = waiting_.find(id);
        if (it == waiting_.end()) return;
        const Reply late = std::move(it->second.reply);
        waiting_.erase(it);
        Json error = Json::object();
        error.set("ok", false).set("error", "os-agentd가 응답하지 않아요");
        if (late) late(false, error);
    });
    waiting_[id] = {std::move(reply), timeout};
    requests_.send(message.dump() + "\n");
}

void AgentService::onReply(std::string_view line) {
    const auto json = Json::parse(line);
    if (!json) return;
    const auto it = waiting_.find((*json)["reqId"].integer(-1));
    if (it == waiting_.end()) return;
    const Waiting done = std::move(it->second);
    waiting_.erase(it);
    reactor_.cancel(done.timeout);
    if (done.reply) done.reply((*json)["ok"].boolean(), *json);
}

void AgentService::failRequests() {
    const auto lost = std::move(waiting_);
    waiting_.clear();
    Json error = Json::object();
    error.set("ok", false).set("error", "os-agentd 연결이 끊겼어요");
    for (const auto& [id, waiting] : lost) {
        reactor_.cancel(waiting.timeout);
        if (waiting.reply) waiting.reply(false, error);
    }
}

void AgentService::ping(Reply reply) {
    Json message = Json::object();
    message.set("op", "ping");
    request(std::move(message), [this, reply = std::move(reply)](bool ok, const Json& r) {
        if (ok) {
            status_.version = r["version"].string();
            status_.defaultEngine = r["defaultEngine"].string();
            status_.configError = r["configError"].string();
            status_.availableEngines = strings(r["availableEngines"]);
            status_.runningCount = int(r["runningCount"].integer());
            changed.emit();
        }
        if (reply) reply(ok, r);
    });
}

void AgentService::ask(const AgentAsk& question, std::function<void(bool, const std::string&)> done) {
    if (trim(question.prompt).empty()) {
        if (done) reactor_.post([done] { done(false, "질문이 비어 있어요"); });
        return;
    }
    Json context = Json::object();
    if (question.includeWindow) context.set("activeWindow", true);
    if (question.includeSelection) context.set("selection", question.selection.empty() ? Json(true) : Json(question.selection));
    if (question.includeClipboard) context.set("clipboard", question.clipboard.empty() ? Json(true) : Json(question.clipboard));
    if (!question.screenshotPath.empty()) context.set("screenshotPath", question.screenshotPath);
    else if (question.includeScreenshot) context.set("screenshot", true);
    const std::string engine = question.engine.empty() ? "default" : question.engine;
    Json message = Json::object();
    message.set("op", "submit").set("prompt", std::string(trim(question.prompt))).set("engine", engine)
        .set("lane", question.deep ? "deep" : "fast").set("context", std::move(context))
        .set("sessionId", question.sessionId);
    request(std::move(message), [this, question, done = std::move(done)](bool ok, const Json& reply) {
        if (ok) {
            AgentTask task = parseTask(reply["task"]);
            const std::string id = task.id;
            // The event about it may have been faster and newer
            if (!this->task(id)) put(std::move(task));
            changed.emit();
            if (done) done(true, id);
            return;
        }
        // Show the failure where the answer would have been
        AgentTask failed;
        failed.id = "local-" + std::to_string(nowMs()) + "-" + std::to_string(lastRequest_);
        failed.prompt = question.prompt;
        failed.engine = question.engine;
        failed.lane = question.deep ? "deep" : "fast";
        failed.sessionId = question.sessionId;
        failed.status = "error";
        failed.error = reply["error"].string("작업을 시작하지 못했어요");
        failed.createdAtMs = failed.finishedAtMs = nowMs();
        failed.local = true;
        const std::string error = failed.error;
        put(std::move(failed));
        changed.emit();
        if (done) done(false, error);
    });
}

void AgentService::cancel(const std::string& taskId, Reply reply) {
    Json message = Json::object();
    message.set("op", "cancel").set("taskId", taskId);
    request(std::move(message), std::move(reply));
}

void AgentService::loadFull(const std::string& taskId) {
    const AgentTask* known = task(taskId);
    if (!known || !known->outputTruncated || known->running()) return;
    Json message = Json::object();
    message.set("op", "get").set("taskId", taskId);
    request(std::move(message), [this](bool ok, const Json& reply) {
        if (!ok) return;
        AgentTask full = parseTask(reply["task"]);
        full.outputTruncated = false;
        if (!task(full.id)) return;
        put(std::move(full));
        changed.emit();
    });
}

void AgentService::setConfig(Json patch, Reply reply) {
    Json message = Json::object();
    message.set("op", "config_set").set("config", std::move(patch));
    request(std::move(message), std::move(reply));
}

void AgentService::setDefaultEngine(const std::string& engine) {
    Json patch = Json::object();
    patch.set("defaultEngine", engine);
    setConfig(std::move(patch)); // the event about it updates config()
}

void AgentService::auditTail(int lines, Reply reply) {
    Json message = Json::object();
    message.set("op", "audit_tail").set("lines", lines);
    request(std::move(message), std::move(reply));
}

} // namespace os_services
