// LineProcess on a real event loop with real programs.
#include "LineProcess.h"
#include <sys/wait.h>
#include <cerrno>
#include <chrono>
#include <iostream>

namespace {
int failures = 0;

#define CHECK(...)                                                                    \
    do {                                                                              \
        if (!(__VA_ARGS__)) {                                                         \
            ++failures;                                                               \
            std::cerr << __FILE__ << ":" << __LINE__ << ": " << #__VA_ARGS__ << "\n"; \
        }                                                                             \
    } while (0)

using uiui::wayland::EventLoop;

bool runUntil(EventLoop &loop, const std::function<bool()> &done) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!done() && std::chrono::steady_clock::now() < end) loop.iterate(std::chrono::milliseconds(20));
    return done();
}

struct Run {
    std::vector<std::string> lines;
    std::string errors;
    int code = -1;
    std::unique_ptr<LineProcess> process;
    Run(EventLoop &loop, const std::vector<std::string> &argv) {
        process = std::make_unique<LineProcess>(loop, argv, [this](std::string_view line) { lines.emplace_back(line); },
                                                [this](int exit, const std::string &text) { code = exit, errors = text; });
    }
};
} // namespace

int main() {
    EventLoop loop;
    {
        Run run(loop, {"sh", "-c", "echo one; echo; printf 'two\\nrest'; echo why >&2; exit 3"});
        CHECK(runUntil(loop, [&] { return run.code >= 0; }));
        CHECK(run.code == 3 && run.errors == "why\n" && run.process->exited());
        CHECK(run.lines == std::vector<std::string>{"one", "two"});
    }
    {
        Run run(loop, {"/nonexistent/program"});
        CHECK(run.code == -1); // never from inside the constructor
        CHECK(runUntil(loop, [&] { return run.code >= 0; }));
        CHECK(run.code == 127 && !run.errors.empty());
    }
    {
        // More complaints than a pipe holds do not stop it
        Run run(loop, {"sh", "-c", "head -c 1000000 /dev/zero | tr '\\0' x >&2; echo done"});
        CHECK(runUntil(loop, [&] { return run.code >= 0; }));
        CHECK(run.code == 0 && run.lines == std::vector<std::string>{"done"} && run.errors.size() == 2048);
    }
    {
        // Hung up on by the one who reads the line
        std::unique_ptr<LineProcess> process;
        std::string kept = "a capture that lives in the callback and has to outlast it";
        int lines = 0, exits = 0;
        process = std::make_unique<LineProcess>(loop, std::vector<std::string>{"sh", "-c", "echo a; echo b; exec sleep 60"},
            [&, kept](std::string_view) {
                process->hangUp();
                lines += kept.starts_with("a capture");
            }, [&](int, const std::string &) { ++exits; });
        CHECK(runUntil(loop, [&] { return process->exited(); }));
        CHECK(lines == 1 && exits == 0);
    }
    {
        // Or taken away altogether
        std::unique_ptr<LineProcess> process;
        int lines = 0;
        process = std::make_unique<LineProcess>(loop, std::vector<std::string>{"sh", "-c", "echo a; echo b; exit 0"},
            [&](std::string_view) { ++lines, process.reset(); }, [](int, const std::string &) {});
        CHECK(runUntil(loop, [&] { return lines > 0; }));
        for (int i = 0; i < 5; ++i) loop.iterate(std::chrono::milliseconds(10));
        CHECK(lines == 1);
        while (waitpid(-1, nullptr, 0) > 0) {} // this one had no time to end before it was let go
    }
    CHECK(waitpid(-1, nullptr, WNOHANG) < 0 && errno == ECHILD); // all others were reaped
    std::cout << (failures ? "failed\n" : "passed\n");
    return failures > 0;
}
