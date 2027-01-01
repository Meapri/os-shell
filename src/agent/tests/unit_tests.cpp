#include "agent_logic.hpp"
#include "check.hpp"
#include "os_shell/agent/agent_hub_panel.hpp"
#include "os_shell/agent/quick_agent_panel.hpp"
#include "rgba_image.hpp"

#include "os_services/event_loop.hpp"
#include "os_services/paths.hpp"
#include "os_services/process.hpp"

#include <filesystem>
#include <fstream>
#include <unistd.h>

using namespace os_shell::agent;
using namespace os_services;

namespace {
AgentTask makeTask(std::string id, std::string status = "done") {
    AgentTask task;
    task.id = std::move(id);
    task.status = std::move(status);
    task.engine = "claude";
    task.lane = "fast";
    task.sessionId = "session-of-" + task.id;
    return task;
}

HyprWindow makeWindow(int workspace) {
    HyprWindow window;
    window.address = "0x" + std::to_string(workspace);
    window.workspaceId = workspace;
    return window;
}

// The installed os-agentd in a directory of its own, with a scripted engine.
struct Daemon final : Service {
    std::string root;
    Reactor reactor;
    ProcessRunner runner{reactor};
    ProcessRunner::Id process = 0;

    Daemon() {
        std::string name = std::filesystem::temp_directory_path().string() + "/os-shell-agent-XXXXXX";
        root = mkdtemp(name.data());
        std::filesystem::create_directories(root + "/config/os-agent");
        std::filesystem::create_directories(root + "/run");
        std::filesystem::permissions(root + "/run", std::filesystem::perms::owner_all);
        std::ofstream(root + "/config/os-agent/config.json")
            << "{\"defaultEngine\":\"claude\",\"engines\":{\"claude\":{\"bin\":\"" TEST_ENGINE "\"}}}";
    }

    ~Daemon() override {
        runner.kill(process);
        usleep(200'000);
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }

    static std::string program() {
        return paths::localBin() + "/os-agentd";
    }

    std::string socket() const {
        return root + "/run/os-agentd.sock";
    }

    void start() {
        ProcessOptions options;
        options.timeoutMs = 0;
        options.env = {
            "HOME=" + root,
            "XDG_CONFIG_HOME=" + root + "/config",
            "XDG_STATE_HOME=" + root + "/state",
            "XDG_RUNTIME_DIR=" + root + "/run",
            "FAKE_ENGINE_LOG=" + root + "/engine.log",
            "FAKE_ENGINE_PACE=0.005",
            "WAYLAND_DISPLAY=none",
            "HYPRLAND_INSTANCE_SIGNATURE=none",
            "DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent",
        };
        process = runner.run({"python3", program()}, {}, options);
    }

    std::string engineLog() const {
        std::ifstream file(root + "/engine.log");
        std::ostringstream text;
        text << file.rdbuf();
        return text.str();
    }

    const char *name() const override {
        return "daemon";
    }

    int fd() const override {
        return reactor.fd();
    }

    void dispatch() override {
        reactor.dispatch();
    }
};
} // namespace

// ---- Asking ----

TEST(ask_carries_the_toggled_context) {
    const auto usual = makeAsk("질문", "codex", false, "s-7", {});
    CHECK_EQ(usual.prompt, std::string("질문"));
    CHECK_EQ(usual.engine, std::string("codex"));
    CHECK_EQ(usual.sessionId, std::string("s-7"));
    CHECK(!usual.deep);
    CHECK(usual.includeWindow && usual.includeSelection);
    CHECK(!usual.includeClipboard && !usual.includeScreenshot);
    // Every combination ends up in its own field.
    for (int bits = 0; bits < 16; ++bits) {
        const ContextFlags flags{bool(bits & 1), bool(bits & 2), bool(bits & 4), bool(bits & 8)};
        const auto ask = makeAsk("x", "claude", bits & 1, "", flags);
        CHECK_EQ(ask.includeWindow, flags.window);
        CHECK_EQ(ask.includeSelection, flags.selection);
        CHECK_EQ(ask.includeClipboard, flags.clipboard);
        CHECK_EQ(ask.includeScreenshot, flags.screenshot);
        CHECK_EQ(ask.deep, bool(bits & 1));
        // Left to the daemon to capture.
        CHECK(ask.selection.empty() && ask.clipboard.empty() && ask.screenshotPath.empty());
    }
}

TEST(follow_up_keeps_the_session_of_its_engine) {
    auto task = makeTask("a");
    CHECK_EQ(followUpSession(&task, "claude"), std::string("session-of-a"));
    CHECK_EQ(followUpSession(&task, "codex"), std::string());
    CHECK_EQ(followUpSession(nullptr, "claude"), std::string());
    task.local = true;
    CHECK_EQ(followUpSession(&task, "claude"), std::string());
}

// ---- Streaming ----

TEST(task_detail_says_who_and_since_when) {
    os_services::AgentTask task;
    task.engine = "claude";
    task.createdAtMs = 1'000;
    task.status = "running";
    CHECK_EQ(taskDetail(task, 2'000), std::string("Claude, 작업 중"));
    CHECK_EQ(taskDetail(task, 1'000 + 3 * 60'000), std::string("Claude, 3분째 작업 중"));
    CHECK_EQ(taskDetail(task, 1'000 + 125 * 60'000), std::string("Claude, 2시간째 작업 중"));
    task.lane = "deep";
    task.status = "done";
    task.finishedAtMs = 61'000;
    CHECK_EQ(taskDetail(task, 62'000), std::string("Claude 깊게, 방금 끝남"));
    CHECK_EQ(taskDetail(task, 61'000 + 5 * 60'000), std::string("Claude 깊게, 5분 전에 끝남"));
    task.lane = "fast";
    task.status = "cancelled";
    CHECK_EQ(taskDetail(task, 62'000), std::string("Claude, 방금 멈춤"));
    task.status = "error";
    CHECK_EQ(taskDetail(task, 62'000), std::string("Claude, 방금 실패"));
}

TEST(code_listings_number_the_lines_of_a_diff) {
    auto plain = openListing("```cpp");
    CHECK(!plain.diff);
    CHECK(readCode("+ not a sign", plain) == (CodeLine{"", "", "+ not a sign"}));

    auto diff = openListing("```diff");
    CHECK(diff.diff);
    CHECK(!readCode("--- a/x.cpp", diff));
    CHECK(!readCode("+++ b/x.cpp", diff));
    CHECK(!readCode("@@ -8,3 +8,4 @@ int main()", diff));
    CHECK_EQ(diff.digits, size_t(2));
    CHECK_EQ(readCode(" same", diff)->text, std::string("same"));
    const auto removed = readCode("-old", diff), added = readCode("+new", diff);
    CHECK(removed && removed->sign == "-" && removed->text == "old");
    CHECK(added && added->sign == "+" && added->text == "new");
    CHECK_EQ(added->number.substr(added->number.find_first_not_of(' ')), std::string("9"));
    // A removed line that looks like a header is code once the hunk is open.
    CHECK_EQ(readCode("--- x", diff)->text, std::string("-- x"));
    CHECK_EQ(diff.line, 10);
    CHECK(!readCode("@@ garbage", diff));
    // Numbers no file has, whose sum would not fit
    auto huge = openListing("```diff");
    CHECK(!readCode("@@ -1,2147483647 +2147483647,2147483647 @@", huge));
    CHECK(readCode("+x", huge));
    CHECK(huge.line > 0 && huge.digits <= 9);
}

TEST(stream_appends_and_never_doubles) {
    StreamText stream;
    CHECK(stream.sync("a", "") == StreamText::Change::Replaced);
    CHECK(stream.sync("a", "안") == StreamText::Change::Appended);
    CHECK(stream.sync("a", "안녕") == StreamText::Change::Appended);
    CHECK(stream.sync("a", "안녕") == StreamText::Change::None);
    CHECK_EQ(stream.text(), std::string("안녕"));
    // The daemon cut the start of a long answer off, or sent it whole.
    CHECK(stream.sync("a", "…녕") == StreamText::Change::Replaced);
    // The same text in another task is another answer.
    CHECK(stream.sync("b", "…녕") == StreamText::Change::Replaced);
    CHECK_EQ(stream.key(), std::string("b"));
}

TEST(markdown_lines) {
    bool inCode = false;
    TextBlock block;
    CHECK(parseLine("## 제목 `코드`", inCode, block));
    CHECK(block.kind == TextBlock::Kind::Heading && block.level == 2 && block.spans.size() == 2);
    CHECK(parseLine("  - **굵게** 그리고", inCode, block));
    CHECK(block.kind == TextBlock::Kind::Bullet && block.level == 1);
    CHECK((block.spans == std::vector<TextSpan>{{"굵게", true, false}, {" 그리고", false, false}}));
    CHECK(parseLine("12. 열둘", inCode, block) && block.marker == "12.");
    // Half of it has arrived yet, or it is not markup at all.
    CHECK(parseLine("a **b `c", inCode, block) && block.spans.size() == 1 && block.spans[0].text == "a **b `c");
    CHECK(parseLine("2 * 3 #4", inCode, block) && block.kind == TextBlock::Kind::Body);
    CHECK(!parseLine("```sh", inCode, block) && inCode);
    CHECK(parseLine("  - **x**", inCode, block) && block.kind == TextBlock::Kind::Code);
    CHECK_EQ(block.spans[0].text, std::string("  - **x**"));
    CHECK(!parseLine("```", inCode, block) && !inCode);
}

// ---- Tasks ----

TEST(task_selection) {
    const std::vector<AgentTask> tasks{makeTask("new", "running"), makeTask("mid"), makeTask("old")};
    CHECK_EQ(selectTask(tasks, "", ""), std::string("new"));
    CHECK_EQ(selectTask(tasks, "old", "mid"), std::string("old"));
    CHECK_EQ(selectTask(tasks, "", "mid"), std::string("mid"));   // a new task does not take over
    CHECK_EQ(selectTask(tasks, "gone", "mid"), std::string("mid"));
    CHECK_EQ(selectTask(tasks, "gone", "gone"), std::string("new"));
    CHECK_EQ(selectTask({}, "a", "b"), std::string());
    CHECK_EQ(stepTask(tasks, "mid", 1), std::string("old"));
    CHECK_EQ(stepTask(tasks, "old", 1), std::string("old"));
    CHECK_EQ(stepTask(tasks, "new", -1), std::string("new"));
    CHECK_EQ(stepTask({}, "new", 1), std::string());
}

TEST(task_labels) {
    auto task = makeTask("a", "running");
    CHECK_EQ(activity(task), std::string("생각하는 중"));
    task.output = "x";
    CHECK_EQ(activity(task), std::string("답변 작성 중"));
    task.currentTool = "Bash";
    CHECK_EQ(activity(task), std::string("실행 중 · Bash"));
    task.status = "done";
    task.toolLog = {"Bash · ls", "Read · x"};
    task.createdAtMs = 1'000;
    task.finishedAtMs = 63'000;
    CHECK_EQ(activity(task), std::string("완료 · 도구 2회 · 1분 2초"));
    CHECK_EQ(progress(task, 900'000), std::string("완료, 1분 2초"));
    task.status = "running";
    CHECK_EQ(progress(task, 3'000), std::string("Bash 실행 중, 2초"));
    task.currentTool.clear();
    CHECK_EQ(progress(task, 1'100), std::string("생성 중"));
    task.output.clear();
    CHECK_EQ(progress(task, 13'000), std::string("생각하는 중, 12초"));
    CHECK_EQ(engineLane(task), std::string("Claude · Fast"));
    CHECK_EQ(relativeTime(0, 100), std::string());
    CHECK_EQ(relativeTime(1, 30'000), std::string("방금"));
    CHECK_EQ(relativeTime(1, 5 * 60'000 + 1), std::string("5분 전"));
    CHECK_EQ(relativeTime(1, 49 * 3'600'000), std::string("2일 전"));
}

// ---- Preview ----

TEST(spaces_with_windows_only) {
    const std::vector<HyprWindow> windows{
        makeWindow(1), makeWindow(95), makeWindow(91), makeWindow(91), makeWindow(100), makeWindow(89)
    };
    CHECK((occupiedSpaces(windows) == std::vector<int>{91, 95}));
    CHECK_EQ(chooseSpace({91, 95}, 95), 95);
    CHECK_EQ(chooseSpace({91, 95}, 93), 91);
    CHECK_EQ(chooseSpace({}, 91), 0);
}

TEST(preview_only_while_visible) {
    ScreencopyService screencopy("no-such-display");
    {
        PreviewGate gate(&screencopy);
        CHECK(!screencopy.previewVisible());
        CHECK(!gate.update(false, 91));
        CHECK(!screencopy.previewVisible());
        CHECK(gate.update(true, 91));
        CHECK(screencopy.previewVisible() && gate.space() == 91);
        CHECK(!gate.update(true, 91));
        CHECK(gate.update(true, 95) && screencopy.previewVisible());
        CHECK(gate.update(true, 0)); // its last window closed
        CHECK(!screencopy.previewVisible());
        // Never a space of the user's.
        CHECK(!gate.update(true, 3) && !gate.update(true, 89) && !gate.update(true, 100));
        CHECK(!screencopy.previewVisible());
        gate.update(true, 90);
        gate.close();
        CHECK(!screencopy.previewVisible() && gate.space() == 0);
        gate.update(true, 99);
        gate.failed();
        CHECK(!screencopy.previewVisible());
        CHECK(gate.update(true, 99)); // tries again
        CHECK(screencopy.previewVisible());
    }
    CHECK(!screencopy.previewVisible()); // and not after the panel is gone
    CHECK(!screencopy.connected());
    CHECK_EQ(screencopy.framesRequested(), uint64_t(0));
}

TEST(preview_without_the_service) {
    PreviewGate gate(nullptr);
    CHECK(!gate.update(true, 91));
    gate.close();
    CHECK_EQ(gate.space(), 0);
}

TEST(frames_become_images) {
    auto frame = std::make_shared<RgbaImage>();
    frame->width = 2;
    frame->height = 1;
    frame->pixels = {10, 20, 30, 255, 40, 50, 60, 128};
    auto image = imageFromRgba(frame, 1.5);
    CHECK(image != nullptr);
    CHECK_EQ(image->pixelSize().width, 2.0);
    std::vector<uint8_t> pixels;
    CHECK(image->source()->rasterize(2, 1, {2, 1}, pixels));
    CHECK((pixels == std::vector<uint8_t>{30, 20, 10, 255, 60, 50, 40, 128}));
    // Into a larger buffer, as a texture atlas asks.
    CHECK(image->source()->rasterize(3, 2, {2, 1}, pixels));
    CHECK_EQ(pixels.size(), size_t(24));
    CHECK_EQ(int(pixels[4]), 60);
    CHECK_EQ(int(pixels[11]), 0);
    CHECK(image->source()->rasterizeRegion({1, 0, 1, 1}, pixels));
    CHECK((pixels == std::vector<uint8_t>{60, 50, 40, 128}));
    CHECK(!image->source()->rasterizeRegion({1, 0, 2, 1}, pixels));
    frame->premultiplied = false;
    CHECK(imageFromRgba(frame)->source()->rasterize(2, 1, {2, 1}, pixels));
    CHECK((pixels == std::vector<uint8_t>{30, 20, 10, 255, 30, 25, 20, 128}));
    CHECK(imageFromRgba(nullptr) == nullptr);
    frame->pixels.resize(4);
    CHECK(imageFromRgba(frame) == nullptr);
}

TEST(lazy_construction_and_pre_open_safety) {
    // Constructing both agent panels without a compositor proves zero Wayland/Vulkan/Timer/View work at boot.
    alignas(uiui::wayland::WaylandApp) unsigned char dummyAppStorage[sizeof(uiui::wayland::WaylandApp)]{};
    auto &dummyApp = *reinterpret_cast<uiui::wayland::WaylandApp *>(dummyAppStorage);
    os_shell::ShellContext context{dummyApp, nullptr, {}, {}};

    os_shell::QuickAgentPanel quick(context);
    os_shell::AgentHubPanel hub(context);

    CHECK(!quick.isVisible());
    CHECK(!hub.isVisible());

    quick.setAppearance(false);
    quick.setAppearance(true);
    quick.hide();
    quick.setVisible(false);

    hub.setAppearance(false);
    hub.setAppearance(true);
    hub.hide();
    hub.setVisible(false);

    const auto q = quick.snapshot();
    CHECK(!q.visible && !q.onScreen && q.presents == 0);
    const auto h = hub.snapshot();
    CHECK(!h.visible && !h.onScreen && h.presents == 0 && h.previewSpace == 0);

    quick.shutdown();
    hub.shutdown();
    // Post-shutdown calls stay safe and never open.
    quick.setAppearance(false);
    quick.openWithPrompt("ignored");
    hub.setAppearance(false);
    hub.openTask("ignored");
    CHECK(!quick.isVisible());
    CHECK(!hub.isVisible());
}

// ---- With the real daemon ----

TEST(daemon_stream_and_follow_up) {
    if (!fileExists(Daemon::program())) {
        std::cout << "skipped: no os-agentd installed\n";
        std::exit(77);
    }
    Daemon daemon;
    AgentService agent(daemon.socket());
    EventLoop loop;
    loop.add(daemon);
    loop.add(agent);
    agent.start();
    daemon.start();
    CHECK(loop.runUntil([&] { return agent.online(); }, 8000));

    StreamText stream;
    std::string shown;
    int appended = 0;
    int replaced = 0;
    const auto sync = [&](const std::string &id) {
        const auto *task = agent.task(id);
        if (!task) {
            return;
        }
        const auto change = stream.sync(id, answerText(*task));
        appended += change == StreamText::Change::Appended;
        replaced += change == StreamText::Change::Replaced;
    };
    agent.delta.connect([&](const std::string &id, const std::string &) { id == shown ? sync(id) : void(); });
    agent.changed.connect([&] { sync(shown); });
    agent.ask(makeAsk("길게 설명해 줘", "claude", false, "", {false, false, false, false}),
              [&](bool ok, const std::string &id) {
                  CHECK(ok);
                  shown = id;
              });
    CHECK(loop.runUntil([&] { return agent.task(shown) && !agent.task(shown)->running(); }, 15000));
    loop.runFor(100);
    const auto *task = agent.task(shown);
    CHECK_EQ(task->status, std::string("done"));
    CHECK_EQ(stream.text(), answerText(*task));
    CHECK(stream.text().starts_with("## 현재") && stream.text().ends_with("드릴게요."));
    CHECK(appended > 3);
    CHECK_EQ(replaced, 1); // only when it first appeared
    CHECK_EQ(task->toolLog.size(), size_t(3));

    // The follow-up resumes the session of the task it follows, in the engine itself.
    const std::string first = shown;
    const std::string session = followUpSession(task, "claude");
    CHECK(!session.empty());
    agent.ask(makeAsk("이어서", "claude", true, session, {false, false, false, false}),
              [&](bool ok, const std::string &id) {
                  CHECK(ok);
                  shown = id;
              });
    CHECK(loop.runUntil([&] { return shown != first && agent.task(shown) && !agent.task(shown)->running(); }, 8000));
    CHECK_EQ(agent.task(shown)->lane, std::string("deep"));
    CHECK_EQ(agent.task(shown)->sessionId, session);
    CHECK(daemon.engineLog().find("resume=" + session + " 이어서") != std::string::npos);
    CHECK_EQ(selectTask(agent.tasks(), "", ""), shown);
    CHECK_EQ(selectTask(agent.tasks(), "", first), first);
    loop.remove(agent);
    loop.remove(daemon);
}

int main(int argc, char **argv) {
    return check::run(argc, argv);
}
