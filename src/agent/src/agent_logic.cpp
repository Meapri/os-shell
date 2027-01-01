#include "agent_logic.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <utility>

namespace os_shell::agent {

using os_services::AgentTask;

os_services::AgentAsk makeAsk(
    std::string prompt, std::string engine, bool deep, std::string sessionId, const ContextFlags &flags
) {
    os_services::AgentAsk ask;
    ask.prompt = std::move(prompt);
    ask.engine = std::move(engine);
    ask.deep = deep;
    ask.sessionId = std::move(sessionId);
    ask.includeWindow = flags.window;
    ask.includeSelection = flags.selection;
    ask.includeClipboard = flags.clipboard;
    ask.includeScreenshot = flags.screenshot;
    return ask;
}

std::string followUpSession(const AgentTask *task, const std::string &engine) {
    return task && !task->local && task->engine == engine ? task->sessionId : std::string();
}

StreamText::Change StreamText::sync(const std::string &key, std::string_view text) {
    if (key == key_ && text.starts_with(text_)) {
        if (text.size() == text_.size()) {
            return Change::None;
        }
        text_.append(text.substr(text_.size()));
        return Change::Appended;
    }
    key_ = key;
    text_ = text;
    return Change::Replaced;
}

std::string
selectTask(const std::vector<AgentTask> &tasks, const std::string &wanted, const std::string &current) {
    const auto exists = [&](const std::string &id) {
        return !id.empty() && std::ranges::find(tasks, id, &AgentTask::id) != tasks.end();
    };
    if (exists(wanted)) {
        return wanted;
    }
    if (exists(current)) {
        return current;
    }
    return tasks.empty() ? std::string() : tasks.front().id;
}

std::string stepTask(const std::vector<AgentTask> &tasks, const std::string &current, int step) {
    if (tasks.empty()) {
        return {};
    }
    const auto at = std::ranges::find(tasks, current, &AgentTask::id);
    const auto index = at == tasks.end() ? 0 : at - tasks.begin() + step;
    return tasks[size_t(std::clamp<std::ptrdiff_t>(index, 0, std::ptrdiff_t(tasks.size()) - 1))].id;
}

const std::string &answerText(const AgentTask &task) {
    return task.output.empty() ? task.finalText : task.output;
}

std::string engineName(std::string_view engine) {
    if (engine == "claude") {
        return "Claude";
    }
    if (engine == "codex") {
        return "Codex";
    }
    return engine == "agy" ? "Agy" : std::string(engine);
}

std::string engineLane(const AgentTask &task) {
    const std::string lane = task.lane == "deep" ? "Deep" : "Fast";
    return task.engine.empty() ? lane : engineName(task.engine) + " · " + lane;
}

std::string statusLabel(const AgentTask &task) {
    if (task.running()) {
        return "실행 중";
    }
    if (task.status == "done") {
        return "완료";
    }
    return task.status == "cancelled" ? "취소" : "오류";
}

std::string activity(const AgentTask &task) {
    if (task.running()) {
        if (!task.currentTool.empty()) {
            return "실행 중 · " + oneLine(task.currentTool);
        }
        return task.output.empty() ? "생각하는 중" : "답변 작성 중";
    }
    std::string result = statusLabel(task);
    if (!task.toolLog.empty()) {
        result += " · 도구 " + std::to_string(task.toolLog.size()) + "회";
    }
    if (const auto took = duration(task.finishedAtMs - task.createdAtMs); !took.empty()) {
        result += " · " + took;
    }
    return result;
}

std::string progress(const AgentTask &task, int64_t nowMs) {
    std::string result = statusLabel(task);
    if (task.running()) {
        const auto tool = oneLine(task.currentTool);
        result = !tool.empty()         ? tool.substr(0, tool.find(" · ")) + " 실행 중"
                 : task.output.empty() ? "생각하는 중"
                                       : "생성 중";
    }
    const auto took = duration((task.running() ? nowMs : task.finishedAtMs) - task.createdAtMs);
    return took.empty() ? result : result + ", " + took;
}

std::string taskDetail(const AgentTask &task, int64_t nowMs) {
    std::string result = engineName(task.engine);
    if (task.lane == "deep") {
        result += result.empty() ? "깊게" : " 깊게";
    }
    std::string state;
    if (task.running()) {
        const int64_t minutes = (nowMs - task.createdAtMs) / 60'000;
        state = minutes < 1    ? "작업 중"
                : minutes < 60 ? std::to_string(minutes) + "분째 작업 중"
                               : std::to_string(minutes / 60) + "시간째 작업 중";
    } else {
        state = task.status == "done" ? "끝남" : task.status == "cancelled" ? "멈춤" : "실패";
        const auto when = relativeTime(task.finishedAtMs > 0 ? task.finishedAtMs : task.createdAtMs, nowMs);
        if (!when.empty()) {
            state = when + (when.ends_with("전") ? "에 " : " ") + state;
        }
    }
    return result.empty() ? state : result + ", " + state;
}

std::string relativeTime(int64_t thenMs, int64_t nowMs) {
    const int64_t minutes = (nowMs - thenMs) / 60'000;
    if (thenMs <= 0) {
        return {};
    }
    if (minutes < 1) {
        return "방금";
    }
    if (minutes < 60) {
        return std::to_string(minutes) + "분 전";
    }
    if (minutes < 24 * 60) {
        return std::to_string(minutes / 60) + "시간 전";
    }
    return std::to_string(minutes / (24 * 60)) + "일 전";
}

std::string duration(int64_t milliseconds) {
    const int64_t seconds = (milliseconds + 500) / 1000;
    if (seconds <= 0) {
        return {};
    }
    if (seconds < 60) {
        return std::to_string(seconds) + "초";
    }
    return std::to_string(seconds / 60) + "분 " + std::to_string(seconds % 60) + "초";
}

int64_t wallClockMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string oneLine(std::string_view text) {
    std::string result;
    for (const char c : text) {
        const bool space = c == ' ' || c == '\n' || c == '\t' || c == '\r';
        if (!space) {
            result += c;
        } else if (!result.empty() && result.back() != ' ') {
            result += ' ';
        }
    }
    if (!result.empty() && result.back() == ' ') {
        result.pop_back();
    }
    return result;
}

// ---- Agent Spaces ----

std::vector<int> occupiedSpaces(const std::vector<os_services::HyprWindow> &windows) {
    std::vector<int> spaces;
    for (const auto &window : windows) {
        if (window.onAgentSpace()) {
            spaces.push_back(window.workspaceId);
        }
    }
    std::ranges::sort(spaces);
    const auto repeated = std::ranges::unique(spaces);
    spaces.erase(repeated.begin(), repeated.end());
    return spaces;
}

int chooseSpace(const std::vector<int> &spaces, int wanted) {
    if (std::ranges::find(spaces, wanted) != spaces.end()) {
        return wanted;
    }
    return spaces.empty() ? 0 : spaces.front();
}

bool PreviewGate::update(bool panelVisible, int space) {
    const int next = service_ && panelVisible && space >= os_services::kAgentSpaceFirst &&
                             space <= os_services::kAgentSpaceLast
                         ? space
                         : 0;
    if (next == space_) {
        return false;
    }
    if (next == 0) {
        close();
        return true;
    }
    space_ = next;
    service_->setPreview(os_services::CaptureTarget::ofWorkspace(next), kMaxWidth, kMaxHeight, kFps);
    service_->setPreviewVisible(true);
    return true;
}

void PreviewGate::close() {
    space_ = 0;
    if (service_) {
        service_->setPreviewVisible(false);
    }
}

void PreviewGate::failed() {
    close();
}

// ---- Transcript ----

namespace {
void parseSpans(std::string_view text, bool bold, std::vector<TextSpan> &spans) {
    std::string plain;
    const auto flush = [&] {
        if (!plain.empty()) {
            spans.push_back({std::exchange(plain, {}), bold, false});
        }
    };
    for (size_t index = 0; index < text.size();) {
        if (text[index] == '`') {
            const auto end = text.find('`', index + 1);
            if (end != text.npos && end > index + 1) {
                flush();
                spans.push_back({std::string(text.substr(index + 1, end - index - 1)), bold, true});
                index = end + 1;
                continue;
            }
        } else if (!bold && text.substr(index).starts_with("**")) {
            const auto end = text.find("**", index + 2);
            if (end != text.npos && end > index + 2) {
                flush();
                parseSpans(text.substr(index + 2, end - index - 2), true, spans);
                index = end + 2;
                continue;
            }
        }
        plain += text[index++];
    }
    flush();
}
} // namespace

bool parseLine(std::string_view line, bool &inCode, TextBlock &block) {
    block = {};
    if (line.ends_with('\r')) {
        line.remove_suffix(1);
    }
    const auto indent = std::min(line.find_first_not_of(" \t"), line.size());
    const auto body = line.substr(indent);
    if (body.starts_with("```")) {
        inCode = !inCode;
        return false;
    }
    if (inCode) {
        block.kind = TextBlock::Kind::Code;
        // An empty line still takes its height.
        block.spans.push_back({line.empty() ? " " : std::string(line), false, true});
        return true;
    }
    if (body.empty()) {
        block.kind = TextBlock::Kind::Space;
        return true;
    }
    if (body == "---" || body == "***") {
        block.kind = TextBlock::Kind::Rule;
        return true;
    }
    const auto hashes = std::min(body.find_first_not_of('#'), body.size());
    if (hashes >= 1 && hashes <= 6 && hashes < body.size() && body[hashes] == ' ') {
        block.kind = TextBlock::Kind::Heading;
        block.level = int(hashes);
        parseSpans(body.substr(hashes + 1), true, block.spans);
        return true;
    }
    const auto digits = std::min(body.find_first_not_of("0123456789"), body.size());
    const bool numbered = digits >= 1 && digits <= 3 && body.substr(digits).starts_with(". ");
    if (numbered || body.starts_with("- ") || body.starts_with("* ")) {
        block.kind = TextBlock::Kind::Bullet;
        block.level = int(std::min<size_t>(indent / 2, 4));
        block.marker = numbered ? std::string(body.substr(0, digits + 1)) : "•";
        parseSpans(body.substr(numbered ? digits + 2 : 2), false, block.spans);
        return true;
    }
    parseSpans(body, false, block.spans);
    return true;
}

Listing openListing(std::string_view fence) {
    const auto name = oneLine(fence.substr(std::min(fence.find_first_not_of("` \t"), fence.size())));
    return {.diff = name == "diff" || name == "patch"};
}

std::optional<CodeLine> readCode(std::string_view line, Listing &listing) {
    if (!listing.diff) {
        return CodeLine{{}, {}, std::string(line)};
    }
    if (line.starts_with("@@")) {
        // @@ -3,2 +3,3 @@: the new file's side
        int first = 0;
        int count = 1;
        if (const auto plus = line.find('+'); plus != line.npos) {
            const char *end = line.data() + line.size();
            // Of the answer's own making: far less than what fits, so that counting on never overflows
            constexpr int kMost = 99'999'999;
            const auto read = std::from_chars(line.data() + plus + 1, end, first);
            if (read.ptr != end && *read.ptr == ',') {
                std::from_chars(read.ptr + 1, end, count);
            }
            first = std::clamp(first, 0, kMost);
            count = std::clamp(count, 0, kMost);
        }
        listing.line = first;
        listing.digits = std::to_string(std::max(first, first + count - 1)).size();
        return std::nullopt;
    }
    if (!listing.line) {
        for (const std::string_view about : {"+++ ", "--- ", "diff ", "index "}) {
            if (line.starts_with(about)) {
                return std::nullopt;
            }
        }
    }
    CodeLine result;
    const char mark = line.empty() ? ' ' : line.front();
    if (mark == '+' || mark == '-') {
        result.sign = mark;
    }
    if (mark == '+' || mark == '-' || (mark == ' ' && line.size() > 1)) {
        line.remove_prefix(1);
    }
    result.text = line.empty() ? " " : line;
    if (listing.line && mark != '-') {
        result.number = std::to_string(listing.line++);
    }
    return result;
}

} // namespace os_shell::agent
