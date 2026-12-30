// What the agent panels decide, apart from how it looks. Nothing here needs a compositor.
#pragma once

#include "os_services/agent_service.hpp"
#include "os_services/hyprland_service.hpp"
#include "os_services/screencopy_service.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace os_shell::agent {

// What a question shares with the agent. The window and the selection go along unless switched off, the
// rest only when asked for.
struct ContextFlags {
    bool window = true;
    bool selection = true;
    bool clipboard = false;
    bool screenshot = false;
    bool operator==(const ContextFlags &) const = default;
};

os_services::AgentAsk makeAsk(
    std::string prompt,
    std::string engine,
    bool deep,
    std::string sessionId,
    const ContextFlags &flags
);

// The session a follow-up continues: sessions belong to one engine, so after a switch it is a new one.
std::string followUpSession(const os_services::AgentTask *task, const std::string &engine);

// The answer on screen. An answer only grows, so one that starts with what is shown is appended to, and the
// text already laid out stays.
class StreamText {
    public:
    enum class Change { None, Appended, Replaced };

    Change sync(const std::string &key, std::string_view text);

    const std::string &text() const {
        return text_;
    }

    const std::string &key() const {
        return key_;
    }

    private:
    std::string key_;
    std::string text_;
};

// The task to show: the one asked for, else the one shown so far, else the newest.
std::string selectTask(
    const std::vector<os_services::AgentTask> &tasks, const std::string &wanted, const std::string &current
);

// The neighbor of `current`, for the arrow keys.
std::string stepTask(const std::vector<os_services::AgentTask> &tasks, const std::string &current, int step);

const std::string &answerText(const os_services::AgentTask &task);
std::string engineName(std::string_view engine);
std::string engineLane(const os_services::AgentTask &task);
std::string statusLabel(const os_services::AgentTask &task);
// What it is doing, or how it ended.
std::string activity(const os_services::AgentTask &task);
// The same in a few words, with the seconds since it began: what somebody who waits wants to know.
std::string progress(const os_services::AgentTask &task, int64_t nowMs);
// A task in the list: who works on it, and since when or how it ended.
std::string taskDetail(const os_services::AgentTask &task, int64_t nowMs);
std::string relativeTime(int64_t thenMs, int64_t nowMs);
std::string duration(int64_t milliseconds);
int64_t wallClockMs();
std::string oneLine(std::string_view text);

// ---- Agent Spaces ----

// The Agent Spaces with windows, in order.
std::vector<int> occupiedSpaces(const std::vector<os_services::HyprWindow> &windows);
// `wanted` while it has windows, else the first that does, else 0.
int chooseSpace(const std::vector<int> &spaces, int wanted);

// Owns the live preview: frames are captured only while a visible panel shows a space, and closing it leaves
// neither a capture nor a Wayland connection behind.
class PreviewGate {
    public:
    static constexpr int kMaxWidth = 672;
    static constexpr int kMaxHeight = 420;
    static constexpr int kFps = 12;

    explicit PreviewGate(os_services::ScreencopyService *service) : service_(service) {}

    ~PreviewGate() {
        close();
    }

    PreviewGate(const PreviewGate &) = delete;
    PreviewGate &operator=(const PreviewGate &) = delete;

    // Returns whether what is previewed changed. `space` 0 is none.
    bool update(bool panelVisible, int space);
    void close();
    // After a failed capture, which stops the preview: the next update starts it again.
    void failed();

    int space() const {
        return space_;
    }

    private:
    os_services::ScreencopyService *service_;
    int space_ = 0;
};

// ---- Transcript ----

struct TextSpan {
    std::string text;
    bool bold = false;
    bool code = false;
    bool operator==(const TextSpan &) const = default;
};

// One line of an answer, with the bit of Markdown agents write.
struct TextBlock {
    enum class Kind { Body, Heading, Bullet, Code, Space, Rule };
    Kind kind = Kind::Body;
    int level = 0; // of a heading; indentation of a bullet
    std::string marker;
    std::vector<TextSpan> spans;
};

// `inCode` carries the state of a ``` fence from line to line. A fence itself gives no block.
bool parseLine(std::string_view line, bool &inCode, TextBlock &block);

// A listing between two fences as it is read. In a diff, a hunk's header tells where its lines are in the file.
struct Listing {
    bool diff = false;
    int line = 0;      // of the next one, 0 if unknown
    size_t digits = 0; // of the longest number in the hunk
};
struct CodeLine {
    std::string number, sign, text;
    bool operator==(const CodeLine &) const = default;
};
Listing openListing(std::string_view fence);
// Nothing for a line that only describes the diff.
std::optional<CodeLine> readCode(std::string_view line, Listing &listing);

} // namespace os_shell::agent
