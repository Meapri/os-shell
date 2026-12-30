#include "agentd.hpp"

using namespace os_services;

TEST(real_daemon) {
    if (!fileExists(Agentd::program())) {
        std::cout << "skipped: no os-agentd installed\n";
        exit(77);
    }
    Agentd daemon;
    AgentService agent(daemon.socket());
    EventLoop loop;
    loop.add(daemon);
    loop.add(agent);
    agent.start();
    loop.runFor(200);
    CHECK(!agent.online());
    daemon.start(); // found through inotify, not by polling
    CHECK(loop.runUntil([&] { return agent.online() && !agent.status().version.empty(); }, 5000));
    CHECK_EQ(agent.status().defaultEngine, "claude");
    CHECK(agent.tasks().empty());
    bool pong = false;
    agent.ping([&](bool ok, const Json&) { pong = ok; });
    CHECK(loop.runUntil([&] { return pong; }, 2000));

    std::string id, streamed, finished;
    agent.delta.connect([&](const std::string&, const std::string& text) { streamed += text; });
    agent.taskFinished.connect([&](const AgentTask& t) { finished = t.finalText; });
    agent.ask({.prompt = "여러 줄\n\"따옴표\" 질문"}, [&](bool ok, const std::string& v) { CHECK(ok); id = v; });
    CHECK(loop.runUntil([&] { return !finished.empty(); }, 5000));
    CHECK_EQ(finished, "안녕하세요");
    CHECK(streamed.starts_with("안녕") && streamed.ends_with("하세요"));
    REQUIRE(agent.task(id));
    CHECK_EQ(agent.task(id)->status, "done");
    CHECK_EQ(agent.task(id)->sessionId, "s-1");
    CHECK_EQ(agent.task(id)->prompt, "여러 줄\n\"따옴표\" 질문");
    CHECK_EQ(agent.task(id)->toolLog.size(), 1u);

    id.clear();
    agent.ask({.prompt = "기다려", .sessionId = "s-1"}, [&](bool, const std::string& v) { id = v; });
    CHECK(loop.runUntil([&] { return !id.empty() && agent.task(id) && !agent.task(id)->currentTool.empty(); }, 5000));
    CHECK_EQ(agent.runningCount(), 1);
    CHECK_EQ(agent.tasks()[0].id, id); // newest first
    loop.runFor(300);
    loop.resetCounters();
    loop.runFor(2000);
    CHECK_EQ(loop.wakeups(), 0u); // also while a task thinks
    agent.cancel(id);
    CHECK(loop.runUntil([&] { return agent.task(id)->status == "cancelled"; }, 5000));

    std::string error;
    agent.ask({.prompt = "x", .engine = "nope"}, [&](bool ok, const std::string& v) { error = ok ? "" : v; });
    CHECK(loop.runUntil([&] { return !error.empty(); }, 3000));

    // The daemon restarts: history comes back, nothing is doubled
    const size_t before = agent.tasks().size();
    daemon.runner.kill(daemon.process);
    CHECK(loop.runUntil([&] { return !agent.online(); }, 3000));
    daemon.start();
    CHECK(loop.runUntil([&] { return agent.online(); }, 5000));
    CHECK_EQ(agent.tasks().size(), before);
}

int main(int argc, char** argv) { return check::runAll(argc, argv); }
