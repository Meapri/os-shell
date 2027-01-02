#include "check.hpp"

#include "os_services/hangul.hpp"
#include "os_services/os_services.hpp"
#include "os_services/paths.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <mutex>
#include <thread>

using namespace os_services;
using check::TempDir;

namespace {

// Hosts a bare Reactor in the event loop
struct ReactorHost final : Service {
    Reactor reactor;
    const char* name() const override { return "test"; }
    int fd() const override { return reactor.fd(); }
    void dispatch() override { reactor.dispatch(); }
};

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

const std::string kCalculator = R"([Desktop Entry]
Type=Application
Name=Calculator
Name[ko]=계산기
Name[ja]=電卓
Comment=Perform arithmetic
Comment[ko]=산술 계산
Exec=gnome-calculator
Icon=calc
Categories=GNOME;GTK;Utility;Calculator;
Keywords=calculation;arithmetic;
Keywords[ko]=계산;연산;
Actions=new;
StartupWMClass=org.gnome.Calculator

[Desktop Action new]
Name=New Window
Name[ko]=새 창
Exec=gnome-calculator --new-window
)";

std::unique_ptr<DesktopAppsService> appsFixture(const TempDir& tmp, bool readOnly = false) {
    tmp.write("apps/org.gnome.Calculator.desktop", kCalculator);
    tmp.write("apps/firefox.desktop", "[Desktop Entry]\nType=Application\nName=Firefox\nGenericName=Web Browser\n"
                                      "GenericName[ko]=웹 브라우저\nExec=/usr/lib/firefox/firefox %u\nIcon=firefox\n"
                                      "Categories=Network;WebBrowser;\nStartupWMClass=firefox\n");
    tmp.write("apps/org.kde.dolphin.desktop", "[Desktop Entry]\nType=Application\nName=Dolphin\nGenericName[ko]=파일 관리자\n"
                                              "Exec=dolphin %u\nIcon=org.kde.dolphin\nCategories=System;FileManager;\n");
    tmp.write("apps/kitty.desktop", "[Desktop Entry]\nType=Application\nName=kitty\nExec=kitty\nCategories=System;TerminalEmulator;\n");
    tmp.write("apps/hidden.desktop", "[Desktop Entry]\nType=Application\nName=계산 도우미\nExec=x\nNoDisplay=true\n");
    tmp.write("apps/kde/sub.desktop", "[Desktop Entry]\nType=Application\nName=Nested\nExec=nested\nTerminal=true\n");
    tmp.write("apps/link.desktop", "[Desktop Entry]\nType=Link\nName=Link\nURL=https://example.org\n");
    tmp.write("apps/broken.desktop", "not a desktop file at all");
    DesktopAppsService::Options o;
    o.applicationDirs = {tmp.path + "/apps", tmp.path + "/system"};
    o.locale = "ko_KR.UTF-8";
    o.historyPath = tmp.path + "/state/history.json";
    o.pinnedPath = tmp.path + "/state/pinned.json";
    o.iconTheme = "hicolor";
    o.readOnly = readOnly;
    std::filesystem::create_directories(tmp.path + "/state");
    std::filesystem::create_directories(tmp.path + "/system");
    return std::make_unique<DesktopAppsService>(o);
}

std::string firstHit(const DesktopAppsService& apps, const char* query) {
    const auto hits = apps.search(query);
    return hits.empty() ? "" : hits[0].app->id;
}

} // namespace

// ---- JSON and framing ----

TEST(json_round_trip) {
    const auto j = Json::parse(R"({"a":[1,-2.5,true,null,"x\n\u00e9\ud83d\ude00"],"big":1798548488743,"o":{"k":"v"}})");
    REQUIRE(j);
    CHECK_EQ((*j)["a"].items().size(), 5u);
    CHECK_EQ((*j)["big"].integer(), 1798548488743);
    CHECK_EQ((*j)["a"].items()[1].number(), -2.5);
    CHECK_EQ((*j)["a"].items()[4].string(), "x\né😀");
    CHECK_EQ((*j)["missing"]["deeper"].string("fallback"), "fallback");
    CHECK(Json::parse(j->dump()) == *j);
}

TEST(json_rejects_malformed) {
    for (const char* bad : {"", "{", "[1,]", "{\"a\"}", "nul", "1 2", "\"open", "{\"a\":1}x", "[\"\\u12\"]", "-", "01x"})
        CHECK(!Json::parse(bad));
    CHECK(!Json::parse(std::string(100000, '['))); // no stack overflow
    CHECK_EQ(Json("a\"b\\\n\x01").dump(), "\"a\\\"b\\\\\\n\\u0001\"");
}

TEST(ndjson_framing) {
    LineBuffer lines;
    std::vector<std::string> got;
    const auto take = [&got](std::string_view l) { got.emplace_back(l); };
    const std::string stream = "{\"n\":1}\n{\"텍스트\":\"가나다\"}\n\n{\"n\":3}\n{\"n\":";
    for (const char c : stream) CHECK(lines.append({&c, 1}, take)); // split inside every UTF-8 sequence
    CHECK_EQ(got.size(), 4u);
    CHECK_EQ(got[1], "{\"텍스트\":\"가나다\"}");
    CHECK_EQ(got[2], "");
    CHECK_EQ(lines.pending(), 5u);
    lines.append("4}\n{\"n\":5}\n", take);
    CHECK_EQ(got[4], "{\"n\":4}");
    CHECK_EQ(got[5], "{\"n\":5}");
    lines.limit = 8;
    CHECK(!lines.append("a line without an end", take));
    CHECK_EQ(lines.pending(), 0u);
}

// ---- Event loop ----

TEST(reactor_timers_and_posts) {
    ReactorHost host;
    EventLoop loop;
    CHECK(loop.add(host));
    std::string order;
    host.reactor.after(30, [&] { order += "c"; });
    host.reactor.after(10, [&] { order += "b"; });
    const auto cancelled = host.reactor.after(15, [&] { order += "X"; });
    host.reactor.post([&] { order += "a"; host.reactor.cancel(cancelled); });
    CHECK(loop.runUntil([&] { return order.size() == 3; }, 1000));
    CHECK_EQ(order, "abc");
    std::thread([&] { host.reactor.post([&] { order += "t"; }); }).join();
    CHECK(loop.runUntil([&] { return order == "abct"; }, 1000));
    loop.resetCounters();
    loop.runFor(300);
    CHECK_EQ(loop.wakeups(), 0u);
}

TEST(process_runner) {
    ReactorHost host;
    EventLoop loop;
    loop.add(host);
    ProcessRunner runner(host.reactor);
    std::vector<ProcessResult> results;
    const auto keep = [&](const ProcessResult& r) { results.push_back(r); };
    ProcessOptions o;
    o.env = {"OS_TEST=값"};
    o.cwd = "/usr";
    runner.run({"sh", "-c", "echo \"$OS_TEST\"; pwd; echo bad >&2; exit 3"}, keep, o);
    CHECK(results.empty());
    CHECK(loop.runUntil([&] { return results.size() == 1; }, 3000));
    CHECK_EQ(results[0].exitCode, 3);
    CHECK_EQ(results[0].out, "값\n/usr\n");
    CHECK_EQ(results[0].err, "bad\n");

    runner.run({"/does/not/exist"}, keep);
    CHECK(loop.runUntil([&] { return results.size() == 2; }, 3000));
    CHECK(!results[1].started && !results[1].ok());

    o = {};
    o.timeoutMs = 80;
    runner.run({"sleep", "10"}, keep, o);
    CHECK(loop.runUntil([&] { return results.size() == 3; }, 3000));
    CHECK(results[2].timedOut);

    // A background grandchild that keeps stdout open must not delay the result
    const int64_t before = nowMs();
    runner.run({"sh", "-c", "sleep 5 & echo done"}, keep);
    CHECK(loop.runUntil([&] { return results.size() == 4; }, 3000));
    CHECK_EQ(results[3].out, "done\n");
    CHECK(nowMs() - before < 2000);

    // No shell fd leaks into applications
    runner.run({"sh", "-c", "ls /proc/self/fd | wc -l"}, keep);
    CHECK(loop.runUntil([&] { return results.size() == 5; }, 3000));
    CHECK_EQ(results[4].out, "4\n"); // 0, 1, 2 and the directory ls reads

    std::vector<std::string> lines;
    bool ended = false;
    runner.stream({"sh", "-c", "echo 1; echo 2; sleep 0.05; echo 3"},
                  [&](std::string_view l) { lines.emplace_back(l); }, [&](const ProcessResult&) { ended = true; });
    CHECK(loop.runUntil([&] { return ended; }, 3000));
    CHECK_EQ(lines.size(), 3u);

    std::string big;
    runner.run({"sh", "-c", "head -c 3000000 /dev/zero | tr '\\0' x"}, [&](const ProcessResult& r) { big = r.out; });
    CHECK(loop.runUntil([&] { return !big.empty(); }, 5000));
    CHECK_EQ(big.size(), 3000000u);
}

// ---- Children ----

namespace {

// Gone, or a zombie that someone else has to reap
bool ended(pid_t pid) {
    const auto stat = readFile("/proc/" + std::to_string(pid) + "/stat");
    return !stat || stat->substr(stat->rfind(')') + 2, 1) == "Z";
}

// Zombies and living children of this process
int children() {
    const std::string self = std::to_string(getpid());
    const auto list = readFile("/proc/" + self + "/task/" + self + "/children");
    return list ? int(std::ranges::count(*list, ' ')) : -1;
}

struct PathGuard {
    std::string before = envOr("PATH", "/usr/bin");
    explicit PathGuard(const std::string& path) { setenv("PATH", path.c_str(), 1); }
    ~PathGuard() { setenv("PATH", before.c_str(), 1); }
};

} // namespace

TEST(watchers_die_with_a_crashed_shell) {
    TempDir tmp;
    const std::string file = tmp.path + "/pid";
    // The shell, which will have no chance to clean up
    const pid_t shell = fork();
    if (shell == 0) {
        ReactorHost host;
        EventLoop loop;
        loop.add(host);
        ProcessRunner runner(host.reactor);
        runner.stream({"sh", "-c", "trap '' TERM HUP PIPE; echo $$ > " + file + ".new; mv " + file + ".new " + file
                                   + "; exec sleep 60"}, {}, {});
        loop.runFor(20000);
        _exit(0);
    }
    EventLoop loop;
    for (int i = 0; i < 300 && !std::filesystem::exists(file); i++) loop.runFor(10);
    const pid_t watcher = std::atoi(tmp.read("pid").c_str());
    REQUIRE(watcher > 1);
    CHECK(!ended(watcher));
    ::kill(shell, SIGKILL);
    waitpid(shell, nullptr, 0);
    for (int i = 0; i < 200 && !ended(watcher); i++) loop.runFor(10);
    CHECK(ended(watcher));
}

TEST(stream_child_environment) {
    ReactorHost host;
    EventLoop loop;
    loop.add(host);
    ProcessRunner runner(host.reactor);
    std::vector<std::string> lines;
    bool done = false;
    ProcessResult result;
    const auto line = [&](std::string_view l) { lines.emplace_back(l); };
    const auto exit = [&](const ProcessResult& r) { result = r; done = true; };

    // Neither blocked nor ignored signals, nor descriptors, come along
    sigset_t block, before;
    sigemptyset(&block);
    sigaddset(&block, SIGUSR1);
    sigprocmask(SIG_BLOCK, &block, &before);
    signal(SIGPIPE, SIG_IGN);
    const int leak = open("/dev/null", O_RDONLY); // without O_CLOEXEC
    ProcessOptions o;
    o.env = {"OS_TEST=값"};
    o.cwd = "/usr";
    runner.stream({"sh", "-c", "echo $OS_TEST; pwd; ls /proc/self/fd | wc -l; grep -E 'Sig(Blk|Ign)' /proc/self/status; "
                               "readlink /proc/self/fd/0; exit 4"}, line, exit, o);
    CHECK(loop.runUntil([&] { return done; }, 3000));
    close(leak);
    sigprocmask(SIG_SETMASK, &before, nullptr);
    CHECK_EQ(result.exitCode, 4);
    REQUIRE(lines.size() == 6);
    CHECK_EQ(lines[0], "값");
    CHECK_EQ(lines[1], "/usr");
    CHECK_EQ(lines[2], "4");
    CHECK_EQ(lines[3], "SigBlk:\t0000000000000000");
    CHECK_EQ(lines[4], "SigIgn:\t0000000000000000");
    CHECK_EQ(lines[5], "/dev/null");

    // What cannot be started says so, and leaves nothing behind
    done = false;
    runner.stream({"/does/not/exist"}, line, exit);
    CHECK(!done);
    CHECK(loop.runUntil([&] { return done; }, 3000));
    CHECK(!result.started);
    CHECK(!result.err.empty());
    done = false;
    o = {};
    o.cwd = "/does/not/exist";
    runner.stream({"true"}, line, exit, o);
    CHECK(loop.runUntil([&] { return done; }, 3000));
    CHECK(!result.started);
    CHECK_EQ(children(), 0);
}

TEST(stopped_children_are_reaped) {
    ReactorHost host;
    EventLoop loop;
    loop.add(host);
    {
        ProcessRunner runner(host.reactor);
        // One that does not listen to SIGTERM
        std::string pid;
        const auto id = runner.stream({"sh", "-c", "trap '' TERM; echo $$; while :; do sleep 0.1; done"},
                                      [&](std::string_view l) { pid = l; }, {});
        CHECK(loop.runUntil([&] { return !pid.empty(); }, 3000));
        runner.kill(id);
        loop.runFor(300);
        CHECK(!ended(std::atoi(pid.c_str())));
        CHECK(loop.runUntil([&] { return children() == 0; }, 4000));

        // Many that end, in every way there is
        int finished = 0;
        for (int i = 0; i < 20; i++) {
            runner.run({"true"}, [&](const ProcessResult&) { finished++; });
            runner.stream({"true"}, {}, [&](const ProcessResult&) { finished++; });
            CHECK(runner.detach({"true"}));
        }
        CHECK(loop.runUntil([&] { return finished == 40 && children() == 0; }, 5000));

        // Endless complaints do not fill the memory
        ProcessResult result;
        bool done = false;
        runner.stream({"sh", "-c", "head -c 3000000 /dev/zero | tr '\\0' x >&2"}, {},
                      [&](const ProcessResult& r) { result = r; done = true; });
        CHECK(loop.runUntil([&] { return done; }, 5000));
        CHECK(!result.err.empty() && result.err.size() <= 65536);

        runner.stream({"sleep", "60"}, {}, {});
        runner.stream({"sh", "-c", "trap '' TERM; while :; do sleep 0.1; done"}, {}, {});
        CHECK_EQ(children(), 2);
    }
    CHECK_EQ(children(), 0); // the destructor does not leave watchers
    loop.runFor(50);
    loop.resetCounters();
    loop.runFor(300);
    CHECK_EQ(loop.wakeups(), 0u);
}

TEST(detach_into_a_scope) {
    TempDir tmp;
    ReactorHost host;
    EventLoop loop;
    loop.add(host);
    ProcessRunner runner(host.reactor);
    const std::string log = tmp.path + "/log";
    tmp.write("bin/app", "#!/bin/sh\necho \"$# $1 [$2] ${IN_SCOPE:-plain}\" >> " + log
                         + "\necho out; echo err >&2\necho alive >> " + log + "\n", true);
    // Stands in for the real one: nothing here reaches the session's systemd
    const std::string fake = "#!/bin/sh\necho \"run $*\" >> " + tmp.path + "/calls\nwhile [ \"$1\" != -- ]; do shift; done\nshift\n";
    tmp.write("bin/systemd-run", fake + "IN_SCOPE=scope exec \"$@\"\n", true);
    const PathGuard path(tmp.path + "/bin:/usr/bin");
    const auto logged = [&](const std::string& text) {
        return loop.runUntil([&] { return std::filesystem::exists(log) && tmp.read("log") == text; }, 3000);
    };
    // A file tells nobody, so the loop needs something to wake it
    std::function<void()> tick = [&] { host.reactor.after(20, tick); };
    tick();

    CHECK(runner.detachScoped({"app", "--toggle", "$HOME %u"}));
    CHECK(logged("2 --toggle [$HOME %u] scope\nalive\n"));
    CHECK(tmp.read("calls").find("--user --scope") != std::string::npos);
    loop.runFor(200);
    CHECK(logged("2 --toggle [$HOME %u] scope\nalive\n")); // once
    CHECK_EQ(children(), 0);

    CHECK(!runner.detachScoped({"no-such-program"}));
    CHECK(!runner.detachScoped({}));

    // No scope to be had: the program starts all the same
    std::filesystem::remove(log);
    tmp.write("bin/systemd-run", "#!/bin/sh\necho 'Failed to connect to user scope bus' >&2\nexit 1\n", true);
    CHECK(runner.detachScoped({"app", "--toggle", ""}));
    CHECK(logged("2 --toggle [] plain\nalive\n"));
    std::filesystem::remove(log);
    std::filesystem::remove(tmp.path + "/bin/systemd-run");
    const PathGuard without(tmp.path + "/bin");
    CHECK(runner.detachScoped({"app", "x", ""}));
    CHECK(logged("2 x [] plain\nalive\n"));
}

// ---- Signals ----

TEST(signal_listeners_that_leave_while_it_is_emitted) {
    Signal<> signal;
    std::string order;
    decltype(signal.connect([] {})) second = 0;
    signal.connect([&] { order += "a"; signal.disconnect(second); });
    second = signal.connect([&] { order += "b"; }); // its owner is gone by then
    signal.connect([&] { order += "c"; signal.connect([&] { order += "d"; }); });
    signal.emit();
    CHECK_EQ(order, "ac");
}

// ---- Files ----

TEST(files_that_are_none) {
    TempDir tmp;
    CHECK_EQ(readFile(tmp.write("plain", "text")).value_or("?"), "text");
    CHECK_EQ(readFile(tmp.write("empty", "")).value_or("?"), "");
    mkfifo((tmp.path + "/fifo").c_str(), 0600); // would wait for a writer
    const int64_t before = nowMs();
    CHECK(!readFile(tmp.path + "/fifo"));
    CHECK(!readFile("/dev/zero")); // would never end
    CHECK(!readFile(tmp.path));
    CHECK(IconResolver::rasterizeFile(tmp.path + "/fifo", 32) == nullptr);
    CHECK(IconResolver::rasterizeFile("/dev/zero", 32) == nullptr);
    CHECK(nowMs() - before < 1000);
}

// ---- Korean search ----

TEST(hangul_matching) {
    const auto quality = [](const char* token, const char* text) {
        return TokenMatcher(normalizeForSearch(token)).quality(normalizeForSearch(text));
    };
    CHECK_EQ(quality("ㄱㅅㄱ", "계산기"), 3);
    CHECK_EQ(quality("ㅅㄱ", "계산기"), 1);
    CHECK_EQ(quality("ㅌㅅㅌ", "Kitty 텍스트 편집기"), 2);
    CHECK_EQ(quality("계사", "계산기"), 3);   // composing 산
    CHECK_EQ(quality("계산ㄱ", "계산기"), 3);
    CHECK_EQ(quality("팡", "파이어폭스"), 3); // ㅇ will move on to the next syllable
    CHECK_EQ(quality("닭", "달가"), 3);       // compound final consonant splits
    CHECK_EQ(quality("닭", "다람"), 0);
    CHECK_EQ(quality("파일", "내 파일 관리"), 2);
    CHECK_EQ(quality("FIRE", "firefox"), 3);
    CHECK_EQ(quality("산기", "계산"), 0);
    CHECK_EQ(quality("한글", "\u1112\u1161\u11ab\u1100\u1173\u11af"), 3); // decomposed
    CHECK(TokenMatcher(U"ㅍㅇㅍㅅ").fuzzy(U"파이어폭스"));
    CHECK(!TokenMatcher(U"ㅍㅇㅍㅅ").fuzzy(U"파일 관리자"));
    CHECK(!TokenMatcher(U"ㅍㅇ").fuzzy(U"파이어폭스")); // too short to guess
    CHECK_EQ(indexLetter("계산기"), "ㄱ");
    CHECK_EQ(indexLetter("까망"), "ㄱ");
    CHECK_EQ(indexLetter("firefox"), "F");
    CHECK_EQ(indexLetter("7zip"), "#");
    CHECK(nameLess("계산기", "Alacritty"));
    CHECK(nameLess("alacritty", "Firefox"));
    CHECK_EQ(utf8Decode("\xff\xc3").size(), 2u); // broken input does not read past the end
}

TEST(desktop_file_parsing) {
    const auto app = DesktopAppsService::parse(kCalculator, "org.gnome.Calculator", "ko_KR.UTF-8");
    REQUIRE(app);
    CHECK_EQ(app->name, "계산기");
    CHECK_EQ(app->unlocalizedName, "Calculator");
    CHECK_EQ(app->comment, "산술 계산");
    CHECK_EQ(app->startupWmClass, "org.gnome.Calculator");
    CHECK_EQ(app->categories.size(), 4u);
    CHECK_EQ(app->keywords[0], "계산");
    CHECK_EQ(app->actions.size(), 1u);
    CHECK_EQ(app->actions[0].name, "새 창");
    CHECK_EQ(DesktopAppsService::parse(kCalculator, "x", "en_US.UTF-8")->name, "Calculator");
    CHECK(!DesktopAppsService::parse("[Desktop Entry]\nType=Link\nName=a\n", "x", "C"));
    CHECK(!DesktopAppsService::parse("", "x", "C"));
    CHECK(DesktopAppsService::parse("[Desktop Entry]\nName=a\nExec=a\nHidden=true\n", "x", "C")->noDisplay);
    CHECK(DesktopAppsService::parse("[Desktop Entry]\nName=a\nExec=a\nTryExec=/no/such/program\n", "x", "C")->noDisplay);
    setenv("XDG_CURRENT_DESKTOP", "Hyprland", 1);
    CHECK(DesktopAppsService::parse("[Desktop Entry]\nName=a\nExec=a\nOnlyShowIn=KDE;\n", "x", "C")->noDisplay);
    CHECK(!DesktopAppsService::parse("[Desktop Entry]\nName=a\nExec=a\nOnlyShowIn=Hyprland;\n", "x", "C")->noDisplay);
}

TEST(exec_parsing) {
    using V = std::vector<std::string>;
    CHECK(DesktopAppsService::parseExec("firefox %u") == V{"firefox"});
    CHECK(DesktopAppsService::parseExec("app --url=%U -x") == (V{"app", "--url=", "-x"}));
    CHECK(DesktopAppsService::parseExec("\"/opt/My App/run\" \"a \\\"b\\\" \\$x\" 100%%") == (V{"/opt/My App/run", "a \"b\" $x", "100%"}));
    DesktopApp app;
    app.name = "이름";
    app.icon = "ico";
    CHECK(DesktopAppsService::parseExec("run %i %c", &app) == (V{"run", "--icon", "ico", "이름"}));
    app.exec = "htop";
    app.terminal = true;
    CHECK(DesktopAppsService::launchArgv(app) == (V{"uwsm", "app", "--", "kitty", "-e", "htop"}));
}

TEST(app_index_and_search) {
    TempDir tmp;
    const auto apps = appsFixture(tmp);
    apps->start();
    CHECK_EQ(apps->apps().size(), 5u); // no hidden, link or broken entries
    CHECK_EQ(apps->apps()[0]->name, "계산기"); // Hangul first
    CHECK(apps->byId("kde-sub") != nullptr);
    CHECK_EQ(firstHit(*apps, "ㄱㅅㄱ"), "org.gnome.Calculator");
    CHECK_EQ(firstHit(*apps, "ㅍㅇㅍㅅ"), "firefox");
    CHECK_EQ(firstHit(*apps, "ㅍㅇㅇㅍㅅ"), "firefox");
    CHECK_EQ(firstHit(*apps, "파이어"), "firefox");
    CHECK_EQ(firstHit(*apps, "calc"), "org.gnome.Calculator"); // the English name still works
    CHECK_EQ(firstHit(*apps, "브라우저"), "firefox");
    CHECK_EQ(firstHit(*apps, "ㅍㅇ ㄱㄹㅈ"), "org.kde.dolphin");
    CHECK_EQ(firstHit(*apps, "터미널"), "kitty");
    CHECK(apps->search("없는앱이름").empty());
    CHECK(apps->search("   ").empty());
    CHECK_EQ(apps->forWindowClass("firefox")->id, "firefox");
    CHECK_EQ(apps->forWindowClass("dolphin")->id, "org.kde.dolphin");
    CHECK_EQ(apps->forWindowClass("ORG.GNOME.CALCULATOR")->id, "org.gnome.Calculator");
    CHECK(apps->forWindowClass("unknown.App") == nullptr);
    CHECK_EQ(apps->categories()[0].apps.size(), 5u);

    // A user's copy hides the system one
    tmp.write("system/firefox.desktop", "[Desktop Entry]\nName=System Firefox\nExec=x\n");
    // A visible app matching StartupWMClass beats a NoDisplay=true helper matching id (e.g. URL handler)
    tmp.write("apps/t3code.desktop",
              "[Desktop Entry]\nType=Application\nName=T3 Code\nExec=t3code %U\nStartupWMClass=com.t3tools.T3Code\n");
    tmp.write("apps/com.t3tools.T3Code.desktop",
              "[Desktop Entry]\nType=Application\nName=T3 Code\nExec=open-url %U\nNoDisplay=true\n");
    apps->rescan();
    CHECK_EQ(apps->byId("firefox")->name, "Firefox");
    const DesktopApp* t3 = apps->forWindowClass("com.t3tools.T3Code");
    CHECK(t3 != nullptr);
    if (t3) CHECK_EQ(t3->id, "t3code");
}

TEST(app_index_follows_installs) {
    TempDir tmp;
    const auto apps = appsFixture(tmp);
    EventLoop loop;
    loop.add(*apps);
    apps->start();
    int changes = 0;
    apps->changed.connect([&] { changes++; });
    for (int i = 0; i < 20; i++)
        tmp.write("apps/new" + std::to_string(i) + ".desktop", "[Desktop Entry]\nName=New" + std::to_string(i) + "\nExec=x\n");
    CHECK(loop.runUntil([&] { return changes > 0; }, 2000));
    CHECK_EQ(apps->apps().size(), 25u);
    loop.runFor(300);
    CHECK_EQ(changes, 1); // the burst counts once
    std::filesystem::remove(tmp.path + "/apps/new0.desktop");
    CHECK(loop.runUntil([&] { return changes == 2; }, 2000));
    CHECK_EQ(apps->apps().size(), 24u);
}

TEST(history_and_pins_persist) {
    TempDir tmp;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    tmp.write("state/history.json", "{\"version\":1,\"apps\":{\"kitty\":{\"n\":3,\"t\":" + std::to_string(now - 1000) + "},\"bad\":{\"n\":-1,\"t\":0}}}\n");
    {
        const auto apps = appsFixture(tmp);
        apps->start();
        CHECK_EQ(apps->history().size(), 1u);
        CHECK_EQ(apps->usageScore("kitty"), 12.0); // 3 launches, today
        apps->remember("firefox");
        CHECK_EQ(apps->recent(5)[0]->id, "firefox");
        CHECK_EQ(apps->pinned()[0]->id, "firefox"); // the default pins
        CHECK_EQ(apps->pinned().size(), 5u);        // filled up
        apps->setPinnedIds({"kitty", "org.gnome.Calculator", "kitty"});
        apps->unpin("kitty");
        apps->pin("firefox");
    }
    const auto saved = Json::parse(tmp.read("state/history.json"));
    REQUIRE(saved);
    CHECK_EQ((*saved)["version"].integer(), 1);
    CHECK_EQ((*saved)["apps"]["kitty"]["n"].integer(), 3);
    CHECK_EQ((*saved)["apps"]["firefox"]["n"].integer(), 1);
    const auto again = appsFixture(tmp);
    again->start();
    CHECK(again->pinnedIds() == (std::vector<std::string>{"org.gnome.Calculator", "firefox"}));
    CHECK_EQ(again->pinned().size(), 2u); // the user's choice, nothing on top

    const auto readOnly = appsFixture(tmp, true);
    readOnly->start();
    readOnly->remember("kitty");
    readOnly->setPinnedIds({});
    CHECK(Json::parse(tmp.read("state/history.json")) == saved);
}

TEST(launch_uses_rule_hook) {
    TempDir tmp;
    const auto apps = appsFixture(tmp);
    apps->start();
    std::vector<std::string> seen;
    LaunchMode mode{};
    apps->ruleLauncher = [&](const DesktopApp&, const std::vector<std::string>& argv, LaunchMode m) {
        seen = argv;
        mode = m;
        return true;
    };
    CHECK(apps->launch(*apps->byId("firefox"), LaunchMode::Floating));
    CHECK(mode == LaunchMode::Floating);
    CHECK(seen == (std::vector<std::string>{"uwsm", "app", "--", "/usr/lib/firefox/firefox"}));
    CHECK_EQ(apps->history().at("firefox").count, 1);
    CHECK(apps->launchAction(*apps->byId("org.gnome.Calculator"), "none") == false);
}

// ---- Icons ----

TEST(icon_rasterization) {
    TempDir tmp;
    const std::string svg = tmp.write("half.svg", R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16">
        <rect width="8" height="16" fill="#ff8000"/><rect x="8" width="8" height="16" fill="#0000ff" fill-opacity="0.5"/></svg>)");
    const ImagePtr p = IconResolver::rasterizeFile(svg, 64);
    REQUIRE(p);
    CHECK_EQ(p->width, 64);
    CHECK_EQ(p->pixels.size(), 64u * 64 * 4);
    const auto pixel = [](const ImagePtr& i, int x, int y) {
        const uint8_t* q = &i->pixels[size_t(y * i->width + x) * 4];
        return std::vector<int>{q[0], q[1], q[2], q[3]};
    };
    CHECK(pixel(p, 10, 30) == (std::vector<int>{255, 128, 0, 255})); // R, G, B, A in memory order
    CHECK_EQ(pixel(p, 50, 30)[2], pixel(p, 50, 30)[3]);              // premultiplied
    const ImagePtr s = IconResolver::rasterizeFile(svg, 64, Alpha::Straight);
    CHECK(std::abs(pixel(s, 50, 30)[2] - 255) <= 1);
    CHECK(std::abs(pixel(s, 50, 30)[3] - 128) <= 1);

    // PNG: 2x1, red and half-transparent green
    const unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00,
        0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0xf4, 0x22, 0x7f, 0x8a};
    CHECK(IconResolver::rasterizeData({reinterpret_cast<const char*>(png), sizeof png}, 32) == nullptr); // truncated
    CHECK(IconResolver::rasterizeData("garbage", 32) == nullptr);
    CHECK(IconResolver::rasterizeData("<svg", 32) == nullptr);
    CHECK(IconResolver::rasterizeFile("/no/such.svg", 32) == nullptr);
    CHECK(IconResolver::rasterizeFile(svg, 0) == nullptr);
    // 30 KB that would become 900 MB
    const std::string bomb = tmp.path + "/bomb.png";
    const std::string script = "import struct,sys,zlib\nc=lambda t,d:struct.pack('>I',len(d))+t+d+struct.pack('>I',zlib.crc32(t+d))\n"
                               "open(sys.argv[1],'wb').write(b'\\x89PNG\\r\\n\\x1a\\n'+c(b'IHDR',struct.pack('>IIBBBBB',15000,15000,1,0,0,0,0))"
                               "+c(b'IDAT',zlib.compress(bytes(1876*15000)))+c(b'IEND',b''))\n";
    REQUIRE(std::system(("python3 -I " + tmp.write("bomb.py", script) + " " + bomb).c_str()) == 0);
    CHECK(std::filesystem::file_size(bomb) < 100000);
    CHECK(IconResolver::rasterizeFile(bomb, 32) == nullptr);

    RgbaImage wide{4, 2, false, {}};
    for (int i = 0; i < 8; i++) wide.pixels.insert(wide.pixels.end(), {200, 100, 50, 255});
    const ImagePtr scaled = IconResolver::scale(wide, 16);
    REQUIRE(scaled);
    CHECK_EQ(pixel(scaled, 8, 1)[3], 0); // letterboxed
    CHECK(pixel(scaled, 8, 8) == (std::vector<int>{200, 100, 50, 255}));
}

TEST(icon_theme_lookup) {
    TempDir tmp;
    const std::string svg = R"(<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16"/>)";
    tmp.write("data/icons/child/index.theme", "[Icon Theme]\nName=Child\nInherits=parent\nDirectories=16x16/apps,48x48/apps\n"
                                              "[16x16/apps]\nSize=16\nType=Fixed\n[48x48/apps]\nSize=48\nType=Fixed\n");
    tmp.write("data/icons/parent/index.theme", "[Icon Theme]\nName=Parent\nDirectories=scalable/apps\n"
                                               "[scalable/apps]\nSize=64\nMinSize=8\nMaxSize=512\nType=Scalable\n");
    tmp.write("data/icons/hicolor/index.theme", "[Icon Theme]\nName=Hicolor\nDirectories=32x32/apps\n[32x32/apps]\nSize=32\n");
    tmp.write("data/icons/child/16x16/apps/a.svg", svg);
    tmp.write("data/icons/child/48x48/apps/a.svg", svg);
    tmp.write("data/icons/parent/scalable/apps/b.svg", svg);
    tmp.write("data/icons/hicolor/32x32/apps/c.svg", svg);
    tmp.write("data/pixmaps/d.svg", svg);
    tmp.write("tray/own.svg", svg);
    tmp.write("config/gtk-3.0/settings.ini", "[Settings]\ngtk-icon-theme-name=child\n");
    setenv("XDG_DATA_HOME", (tmp.path + "/data").c_str(), 1);
    setenv("XDG_DATA_DIRS", (tmp.path + "/nothing").c_str(), 1);
    setenv("XDG_CONFIG_HOME", (tmp.path + "/config").c_str(), 1);
    IconResolver icons;
    const std::string root = tmp.path + "/data/icons/";
    CHECK_EQ(icons.theme(), "child");
    CHECK_EQ(icons.find("a", 48), root + "child/48x48/apps/a.svg");
    CHECK_EQ(icons.find("a", 40), root + "child/48x48/apps/a.svg"); // the closest
    CHECK_EQ(icons.find("a", 16), root + "child/16x16/apps/a.svg");
    CHECK_EQ(icons.find("b", 24), root + "parent/scalable/apps/b.svg");
    CHECK_EQ(icons.find("c.png", 24), root + "hicolor/32x32/apps/c.svg");
    CHECK_EQ(icons.find("d", 24), tmp.path + "/data/pixmaps/d.svg");
    CHECK_EQ(icons.find("b-symbolic-dark", 24), root + "parent/scalable/apps/b.svg");
    CHECK_EQ(icons.find("own", 24, 1, {tmp.path + "/tray"}), tmp.path + "/tray/own.svg");
    CHECK_EQ(icons.find("missing", 24), "");
    CHECK_EQ(icons.find("../../etc/passwd", 24), "");
    CHECK_EQ(icons.find("file://" + root + "child/16x16/apps/%61.svg", 24), root + "child/16x16/apps/a.svg");
    const ImagePtr a48 = icons.load("a", 48);
    CHECK(a48 && a48 == icons.load("a", 48)); // cached
    const ImagePtr b24 = icons.load("b", 24);
    REQUIRE(b24);
    icons.trimImages(1, 64u << 10);
    CHECK(icons.load("b", 24) == b24); // most recently used survives trim
    CHECK(icons.load("a", 48) != a48); // older entry evicted and re-rasterized
    icons.clearImages();
    CHECK(icons.load("b", 24) != b24);
    tmp.write("data/icons/hicolor/32x32/apps/missing.svg", svg);
    tmp.write("config/gtk-3.0/settings.ini", "[Settings]\ngtk-icon-theme-name=parent\n");
    CHECK(icons.reload());
    CHECK_EQ(icons.theme(), "parent");
    CHECK_EQ(icons.find("missing", 24), root + "hicolor/32x32/apps/missing.svg");
    unsetenv("XDG_DATA_HOME");
    unsetenv("XDG_DATA_DIRS");
    unsetenv("XDG_CONFIG_HOME");
}

// ---- Battery, preferences ----

TEST(battery_power_decoding) {
    CHECK_EQ(*decodeBatteryPower(5069000, 11495000).watts, 5.069);
    CHECK(!decodeBatteryPower(5069000, 11495000).corrected);
    // Measured on this machine: 729.183 W at 11.419 V, while energy_now said about 19 W
    const BatteryPower wrapped = decodeBatteryPower(729183000, 11419000);
    REQUIRE(wrapped.watts);
    CHECK(wrapped.corrected);
    CHECK(std::fabs(*wrapped.watts - 19.17) < 0.05);
    CHECK_EQ(*decodeBatteryPower(-5069000, 11495000).watts, 5.069);
    CHECK_EQ(*decodeBatteryPower(0, 11495000).watts, 0.0);
    CHECK(!decodeBatteryPower(729183000, 0).watts);          // no voltage to decode with
    CHECK(!decodeBatteryPower(4000000000000, 11419000).watts); // nonsense stays unknown
    CHECK(!decodeBatteryPower(INT64_MIN, 11419000).watts);
}

TEST(battery_from_sysfs) {
    TempDir tmp;
    const std::string b = "sys/power_supply/BAT0/";
    for (const auto& [k, v] : std::vector<std::pair<const char*, const char*>>{
             {"type", "Battery"}, {"present", "1"}, {"status", "Discharging"}, {"capacity", "45"}, {"power_now", "729183000"},
             {"voltage_now", "11419000"}, {"energy_now", "27471000"}, {"energy_full", "61089000"},
             {"energy_full_design", "62169000"}, {"cycle_count", "1"}})
        tmp.write(b + k, std::string(v) + "\n");
    tmp.write("sys/power_supply/ADP1/type", "Mains\n");
    tmp.write("sys/power_supply/ADP1/online", "0\n");
    tmp.write("sys/power_supply/a_mouse/type", "Battery\n");
    tmp.write("sys/power_supply/a_mouse/scope", "Device\n");
    tmp.write("sys/power_supply/a_mouse/capacity", "7\n");
    tmp.write("sys/backlight/x/brightness", "150\n");
    tmp.write("sys/backlight/x/max_brightness", "300\n");
    tmp.write("sys/backlight/x/actual_brightness", "150\n");
    SystemControlService::Options o;
    o.sysfs = tmp.path + "/sys";
    o.stateDir = tmp.path + "/state";
    o.runtimeDir = tmp.path;
    o.binDir = tmp.path + "/bin";
    o.systemBus = o.watchIme = o.watchAudio = false;
    SystemControlService s(o);
    s.start();
    CHECK(s.battery().available);
    CHECK_EQ(s.battery().percent, 45); // the laptop's, not the mouse's
    CHECK(s.battery().status == BatteryState::Status::Discharging && !s.battery().charging() && !s.battery().onAcPower);
    CHECK(s.battery().wattsCorrected);
    REQUIRE(s.battery().minutesLeft());
    CHECK(std::abs(*s.battery().minutesLeft() - 86) <= 1); // 27.47 Wh / 19.17 W
    CHECK_EQ(s.brightness().value, 0.5);
}

TEST(preferences_persist) {
    TempDir tmp;
    CHECK(BarPrefs::load(tmp.path) == BarPrefs{});
    tmp.write("quickshell-bar-prefs.json", "{\"version\":1,\"edge\":\"left\",\"autoHide\":false,\"windowControlsCorner\":\"nowhere\",\"future\":7}\n");
    BarPrefs prefs = BarPrefs::load(tmp.path);
    CHECK_EQ(prefs.edge, "left");
    CHECK(!prefs.autoHide);
    CHECK_EQ(prefs.windowControlsCorner, "right"); // invalid keeps the default
    prefs.edge = "top";
    CHECK(prefs.save(tmp.path));
    CHECK_EQ(tmp.read("quickshell-bar-edge"), "top\n"); // hmp.lua reads this
    CHECK_EQ(tmp.read("quickshell-bar-prefs.json"),
             "{\"version\":1,\"edge\":\"top\",\"autoHide\":false,\"windowControlsCorner\":\"right\",\"future\":7}\n");
    prefs.edge = "diagonal";
    CHECK(!prefs.save(tmp.path));

    ShellPrefs a(tmp.path + "/os-shell-prefs.json"), b(tmp.path + "/os-shell-prefs.json");
    CHECK(a.set("dockScale", 1.25));
    CHECK(b.set("accent", "#3b82f6")); // another program, another key
    CHECK(a.load());
    CHECK_EQ(a.get("accent").string(), "#3b82f6");
    CHECK_EQ(a.get("dockScale").number(), 1.25);
    tmp.write("os-shell-prefs.json", "{broken");
    CHECK(!a.load());
    CHECK_EQ(a.get("dockScale").number(), 1.25);
}

// ---- System control with scripted tools ----

namespace {

struct FakeTools {
    TempDir tmp;
    std::string oldPath = envOr("PATH", "");

    FakeTools() {
        const std::string log = "echo \"$(basename $0) $*\" >> " + tmp.path + "/log\n";
        const std::string sh = "#!/bin/sh\n";
        tmp.write("bin/hanul-ctl", sh + log + "case $1 in watch) echo '{\"mode\":\"en\",\"active\":true,\"composing\":false}'\n"
                  "exec tail -n0 -F " + tmp.path + "/ime 2>/dev/null;;\n"
                  "toggle) echo '{\"mode\":\"hangul\",\"active\":true,\"composing\":false}' >> " + tmp.path + "/ime;; esac\n", true);
        tmp.write("bin/wpctl", sh + "case $1 in get-volume) case $2 in *SINK*) cat " + tmp.path + "/vol;; *) echo 'Volume: 0.50 [MUTED]';; esac;;\n"
                  "set-volume) " + log + "sleep 0.05; echo \"Volume: $3\" > " + tmp.path + "/vol;;\n"
                  "set-mute) " + log + ";; esac\n", true);
        tmp.write("bin/pactl", sh + "exec tail -n0 -F " + tmp.path + "/pactl 2>/dev/null\n", true);
        tmp.write("bin/brightnessctl", sh + log + "sleep 0.05\n", true);
        tmp.write("bin/nmcli", sh + "case \"$*\" in 'radio wifi') echo enabled;; radio*) " + log + ";;\n"
                  "*list*) printf 'no:90:WPA2:Other\\nyes:60:WPA2:집: 5G\\nno:80:WPA2:집: 5G\\nno:30::Cafe\\nno:99:WPA2:\\n';;\n"
                  "*connect*) " + log + "echo 'Error: no network' >&2; exit 10;; esac\n", true);
        tmp.write("bin/system-theme", sh + log + "sleep 0.05; echo $1 > " + tmp.path + "/state/system-theme\n", true);
        tmp.write("vol", "Volume: 0.38\n");
        tmp.write("ime", "");
        tmp.write("pactl", "");
        tmp.write("state/system-theme", "light\n");
        for (const char* f : {"brightness", "actual_brightness"}) tmp.write(std::string("sys/backlight/x/") + f, "50\n");
        tmp.write("sys/backlight/x/max_brightness", "100\n");
        tmp.write("run/hanul-ime.sock", "");
        setenv("PATH", (tmp.path + "/bin:" + oldPath).c_str(), 1);
    }
    ~FakeTools() { setenv("PATH", oldPath.c_str(), 1); }
    SystemControlService::Options options() const {
        SystemControlService::Options o;
        o.sysfs = tmp.path + "/sys";
        o.stateDir = tmp.path + "/state";
        o.runtimeDir = tmp.path + "/run";
        o.binDir = tmp.path + "/bin";
        o.systemBus = false;
        return o;
    }
    void append(const std::string& file, const std::string& text) const {
        std::ofstream(tmp.path + "/" + file, std::ios::app) << text;
    }
    int logged(const std::string& needle) const {
        int n = 0;
        for (const std::string& l : split(tmp.read("log"), '\n')) n += l.starts_with(needle);
        return n;
    }
};

} // namespace

TEST(system_control_reads_and_reacts) {
    FakeTools fake;
    SystemControlService s(fake.options());
    EventLoop loop;
    loop.add(s);
    int imeChanges = 0;
    s.imeChanged.connect([&] { imeChanges++; });
    s.start();
    CHECK(loop.runUntil([&] { return s.ime().running && s.audio().available && s.network().available; }, 3000));
    CHECK_EQ(s.ime().mode, "en");
    CHECK_EQ(s.audio().volume, 0.38);
    CHECK(s.audio().microphoneMuted);
    CHECK_EQ(s.network().ssid, "집: 5G"); // colon and Hangul inside the name
    CHECK_EQ(s.network().signal, 60);
    CHECK(s.lightMode());

    loop.runFor(200);
    s.toggleIme();
    CHECK(loop.runUntil([&] { return s.ime().mode == "hangul"; }, 3000));
    CHECK_EQ(imeChanges, 2);
    CHECK_EQ(fake.logged("hanul-ctl toggle"), 1);

    // Only sinks, sources and the server matter
    fake.tmp.write("vol", "Volume: 0.80 [MUTED]\n");
    fake.append("pactl", "Event 'new' on client #9\nEvent 'change' on sink-input #3\n");
    loop.runFor(200);
    CHECK_EQ(s.audio().volume, 0.38);
    fake.append("pactl", "Event 'change' on sink #56\n");
    CHECK(loop.runUntil([&] { return s.audio().volume == 0.8; }, 3000));
    CHECK(s.audio().muted);

    // The theme changed from a terminal
    fake.tmp.write("state/system-theme", "dark\n");
    CHECK(loop.runUntil([&] { return !s.lightMode(); }, 2000));
    // Quickshell moved the bar
    fake.tmp.write("state/quickshell-bar-prefs.json", "{\"edge\":\"left\"}");
    CHECK(loop.runUntil([&] { return s.barPrefs().edge == "left"; }, 2000));

    bool listed = false;
    s.listWifi(false, [&](bool ok, std::vector<WifiNetwork> n) {
        listed = ok;
        CHECK_EQ(n.size(), 3u); // access points merged, hidden ones dropped
        CHECK(n[0].connected && n[0].ssid == "집: 5G");
        CHECK_EQ(n[1].ssid, "Other");
    });
    CHECK(loop.runUntil([&] { return listed; }, 3000));
    std::string message;
    s.connectWifi("nope", [&](bool ok, const std::string& m) { message = ok ? "ok" : m; });
    CHECK(loop.runUntil([&] { return !message.empty(); }, 3000));
    CHECK_EQ(message, "Error: no network");

    loop.runFor(400);
    loop.resetCounters();
    loop.runFor(1000);
    CHECK_EQ(loop.wakeups(), 0u);
}

TEST(system_control_merges_slider_writes) {
    FakeTools fake;
    SystemControlService s(fake.options());
    EventLoop loop;
    loop.add(s);
    s.start();
    CHECK(loop.runUntil([&] { return s.audio().available; }, 3000));
    for (int i = 0; i <= 100; i++) {
        s.setVolume(i / 100.0);
        s.setBrightness(i / 100.0);
    }
    CHECK_EQ(s.audio().volume, 1.0); // shown at once
    CHECK_EQ(s.brightness().value, 1.0);
    loop.runFor(600);
    CHECK_EQ(fake.logged("wpctl set-volume"), 2); // the first and the last
    CHECK_EQ(fake.logged("wpctl set-mute"), 0);   // it was not muted
    CHECK_EQ(fake.logged("brightnessctl"), 2);
    CHECK_EQ(fake.logged("brightnessctl -m -c backlight set 5%"), 1); // never black
    CHECK_EQ(fake.logged("brightnessctl -m -c backlight set 100%"), 1);
    CHECK_EQ(s.audio().volume, 1.0);

    s.setLightMode(false);
    s.setLightMode(true);
    s.setLightMode(false);
    CHECK(!s.lightMode());
    loop.runFor(500);
    CHECK_EQ(fake.logged("system-theme"), 2); // one after another, the middle one skipped
    CHECK_EQ(fake.tmp.read("state/system-theme"), "dark\n");
    CHECK(!s.lightMode());
}

TEST(lock_screen_starts_os_lock_or_hyprlock) {
    FakeTools fake;
    const std::string log = "echo \"${0##*/} $*\" >> " + fake.tmp.path + "/log\n";
    fake.tmp.write("bin/pidof", "#!/bin/sh\nexit 1\n", true);
    fake.tmp.write("bin/hyprlock", "#!/bin/sh\n" + log, true);
    fake.tmp.write("bin/os-lock", "#!/bin/sh\n" + log, true);
    // Whatever goes wrong here, nothing may lock the session of whoever runs the tests
    setenv("WAYLAND_DISPLAY", "/nonexistent", 1);
    SystemControlService s(fake.options());
    EventLoop loop;
    loop.add(s);
    s.lockScreen();
    CHECK(loop.runUntil([&] { return fake.logged("os-lock") == 1; }, 3000));
    loop.runFor(200);
    CHECK_EQ(fake.logged("hyprlock"), 0);

    fake.tmp.write("bin/os-lock", "#!/bin/sh\n" + log + "exit 1\n", true); // no Vulkan device, for example
    s.lockScreen();
    CHECK(loop.runUntil([&] { return fake.logged("hyprlock") == 1; }, 3000));
    CHECK_EQ(fake.logged("os-lock"), 2);

    std::filesystem::remove(fake.tmp.path + "/bin/os-lock");
    s.lockScreen();
    CHECK(loop.runUntil([&] { return fake.logged("hyprlock") == 2; }, 3000));
}

TEST(ime_watch_survives_restart) {
    FakeTools fake;
    std::filesystem::remove(fake.tmp.path + "/run/hanul-ime.sock");
    fake.tmp.write("bin/hanul-ctl", "#!/bin/sh\n[ -e " + fake.tmp.path + "/run/hanul-ime.sock ] || exit 1\n"
                   "echo '{\"mode\":\"hangul\",\"active\":true}'\nexec sleep 60\n", true);
    SystemControlService s(fake.options());
    EventLoop loop;
    loop.add(s);
    s.start();
    loop.runFor(800);
    CHECK(!s.ime().running);
    loop.resetCounters();
    loop.runFor(1000);
    CHECK_EQ(loop.wakeups(), 0u); // waiting for hanul-ime costs nothing
    fake.tmp.write("run/hanul-ime.sock", "");
    CHECK(loop.runUntil([&] { return s.ime().running && s.ime().mode == "hangul"; }, 2000));
}

// ---- Agent daemon stand-in for the cases the real one cannot show ----

namespace {

struct FakeDaemon {
    std::string path;
    int listener = -1, client = -1;
    explicit FakeDaemon(std::string p) : path(std::move(p)) {
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        path.copy(a.sun_path, sizeof a.sun_path - 1);
        listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        bind(listener, reinterpret_cast<sockaddr*>(&a), sizeof a);
        listen(listener, 8);
    }
    ~FakeDaemon() {
        if (client >= 0) close(client);
        close(listener);
        unlink(path.c_str());
    }
    std::string accept() {
        client = ::accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        char b[4096];
        const ssize_t n = read(client, b, sizeof b);
        return n > 0 ? std::string(b, size_t(n)) : "";
    }
    void send(const std::string& s) const { [[maybe_unused]] const ssize_t n = write(client, s.data(), s.size()); }
};

} // namespace

TEST(agent_stream_and_reconnect) {
    TempDir tmp;
    const std::string path = tmp.path + "/os-agentd.sock";
    AgentService agent(path);
    EventLoop loop;
    loop.add(agent);
    int finished = 0;
    std::string streamed;
    agent.taskFinished.connect([&](const AgentTask& t) { finished++; CHECK_EQ(t.finalText, "끝"); });
    agent.delta.connect([&](const std::string&, const std::string& d) { streamed += d; });
    agent.start();
    std::string failure;
    agent.ask({.prompt = "질문"}, [&](bool ok, const std::string& e) { failure = ok ? "ok" : e; });
    CHECK(loop.runUntil([&] { return !failure.empty(); }, 1000));
    CHECK(agent.tasks().size() == 1 && agent.tasks()[0].local); // shown where the answer would be
    loop.runFor(200);
    loop.resetCounters();
    loop.runFor(700);
    CHECK_EQ(loop.wakeups(), 0u); // no polling while the daemon is down
    {
        FakeDaemon daemon(path);
        CHECK(loop.runUntil([&] { return !agent.online() && loop.wakeups() > 0; }, 1000));
        loop.runFor(150);
        CHECK_EQ(daemon.accept(), "{\"op\":\"subscribe\"}\n");
        daemon.send("{\"event\":\"snapshot\",\"tasks\":[{\"id\":\"t1\",\"prompt\":\"안녕\\n하세요\",\"status\":\"running\",\"output\":\"가\","
                    "\"toolLog\":[{\"name\":\"Bash\",\"detail\":\"ls  -l\"}],\"createdAt\":5}],\"runningCount\":1}\n{\"event\":\"task_de");
        CHECK(loop.runUntil([&] { return agent.online(); }, 1000));
        CHECK_EQ(agent.tasks().size(), 2u);
        CHECK_EQ(agent.task("t1")->title(), "안녕 하세요");
        CHECK_EQ(agent.task("t1")->toolLog[0], "Bash · ls -l");
        daemon.send("lta\",\"taskId\":\"t1\",\"delta\":\"나\"}\n{\"event\":\"task_delta\",\"taskId\":\"t1\",\"delta\":\"다\"}\nnot json\n");
        CHECK(loop.runUntil([&] { return !streamed.empty(); }, 1000));
        CHECK_EQ(streamed, "나다"); // merged into one update
        CHECK_EQ(agent.task("t1")->output, "가나다");
        daemon.send("{\"event\":\"task_update\",\"task\":{\"id\":\"t1\",\"status\":\"done\",\"output\":\"끝\",\"finalText\":\"끝\"},\"runningCount\":0}\n"
                    "{\"event\":\"task_update\",\"task\":{\"id\":\"t2\",\"status\":\"running\"},\"runningCount\":1}\n");
        CHECK(loop.runUntil([&] { return agent.task("t2") != nullptr; }, 1000));
        CHECK_EQ(finished, 1);
        CHECK_EQ(agent.tasks()[0].id, "t2");
    }
    CHECK(loop.runUntil([&] { return !agent.online(); }, 1000));
    CHECK_EQ(agent.task("t2")->status, "error"); // unknown now
}

// ---- Hyprland stand-in: events when the test says so, and canned answers ----

namespace {

struct FakeHyprland {
    TempDir tmp;
    int requests = -1, events = -1, client = -1;
    std::mutex mutex;
    std::map<std::string, std::string> replies;
    std::thread server;
    std::atomic<int> asked = 0;
    std::atomic<bool> holding = false, waiting = false; // an answer to j/clients

    FakeHyprland() {
        std::filesystem::create_directories(tmp.path + "/hypr/test");
        requests = listenOn("/hypr/test/.socket.sock");
        events = listenOn("/hypr/test/.socket2.sock");
        reply("j/status", R"({"configProvider":"lua"})");
        reply("j/getoption general:layout", R"({"str":"dwindle"})");
        reply("j/workspaces", R"([{"id":1,"name":"1","monitor":"eDP-1"}])");
        reply("j/monitors", R"([{"id":0,"name":"eDP-1","width":1920,"height":1200,"scale":1.5,"focused":true,)"
                            R"("activeWorkspace":{"id":1,"name":"1"},"specialWorkspace":{"id":0,"name":""}}])");
        server = std::thread([this] { serve(); });
    }
    ~FakeHyprland() {
        shutdown(requests, SHUT_RDWR);
        server.join();
        for (const int fd : {requests, events, client})
            if (fd >= 0) close(fd);
    }
    int listenOn(const std::string& file) const {
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        (tmp.path + file).copy(a.sun_path, sizeof a.sun_path - 1);
        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
        listen(fd, 16);
        return fd;
    }
    void serve() {
        for (int fd; (fd = accept4(requests, nullptr, nullptr, SOCK_CLOEXEC)) >= 0; close(fd)) {
            char b[4096];
            const ssize_t n = read(fd, b, sizeof b);
            asked++;
            const std::string request(b, size_t(n > 0 ? n : 0));
            std::string answer;
            {
                const std::lock_guard lock(mutex);
                const auto found = replies.find(request);
                answer = found == replies.end() ? "unknown request" : found->second;
            }
            waiting = holding && request == "j/clients";
            while (holding && waiting) usleep(1000);
            waiting = false;
            [[maybe_unused]] const ssize_t written = write(fd, answer.data(), answer.size());
        }
    }
    void hold() { holding = true; }
    bool held() const { return waiting; } // the answer is made, and not sent
    void release() { holding = false; }
    void cut(const std::string& rest) {
        [[maybe_unused]] const ssize_t n = write(client, rest.data(), rest.size());
        close(std::exchange(client, -1));
    }
    void reply(const std::string& request, std::string answer) {
        const std::lock_guard lock(mutex);
        replies[request] = std::move(answer);
    }
    // The windows at 0xa and 0xb, focused in this order
    void windows(bool withSecond, bool secondFloats = false) {
        std::string list = R"([{"address":"0xa","mapped":true,"class":"one","workspace":{"id":1,"name":"1"},"focusHistoryID":0})";
        if (withSecond)
            list += std::string(R"(,{"address":"0xb","mapped":true,"class":"two","workspace":{"id":1,"name":"1"},"focusHistoryID":1,"floating":)")
                  + (secondFloats ? "true}" : "false}");
        reply("j/clients", list + "]");
    }
    void event(const std::string& line) {
        if (client < 0) client = accept4(events, nullptr, nullptr, SOCK_CLOEXEC);
        [[maybe_unused]] const ssize_t n = write(client, (line + "\n").data(), line.size() + 1);
    }
};

} // namespace

TEST(hyprland_events_that_edit_the_state_are_announced) {
    FakeHyprland fake;
    fake.windows(true);
    HyprlandService s({.runtimeDir = fake.tmp.path, .signature = "test"});
    EventLoop loop;
    loop.add(s);
    REQUIRE(s.start());
    REQUIRE(loop.runUntil([&] { return s.ready(); }, 2000));
    CHECK_EQ(s.windows().size(), 2u);
    CHECK_EQ(s.userWorkspaces()[0].windows, 2);
    REQUIRE(s.activeWindow() != nullptr);
    CHECK_EQ(s.activeWindow()->address, "0xa");
    loop.runFor(50);

    int changes = 0;
    bool floating = false;
    size_t windows = 0;
    int counted = 0;
    s.changed.connect([&] {
        changes++;
        windows = s.windows().size();
        counted = s.userWorkspaces()[0].windows;
        floating = s.window("0xb") && s.window("0xb")->floating;
    });

    // The refresh after each event reads exactly what the event already said
    fake.windows(true, true);
    fake.event("changefloatingmode>>b,1");
    CHECK(loop.runUntil([&] { return changes > 0; }, 1000));
    CHECK(floating);
    loop.runFor(100);
    CHECK_EQ(changes, 1);

    // Not the active one: nothing else would tell
    fake.windows(false);
    fake.event("closewindow>>b");
    CHECK(loop.runUntil([&] { return changes > 1; }, 1000));
    CHECK_EQ(windows, 1u);
    CHECK_EQ(counted, 1);
    CHECK_EQ(s.activeWindow()->address, "0xa");
    loop.runFor(100);
    CHECK_EQ(changes, 2);

    // Nothing new, nothing announced
    fake.event("closewindow>>b");
    fake.event("changefloatingmode>>a,0");
    loop.runFor(100);
    CHECK_EQ(changes, 2);
}

TEST(hyprland_recovers_from_a_broken_answer) {
    FakeHyprland fake;
    fake.windows(true);
    HyprlandService s({.runtimeDir = fake.tmp.path, .signature = "test"});
    EventLoop loop;
    loop.add(s);
    REQUIRE(s.start());
    REQUIRE(loop.runUntil([&] { return s.ready(); }, 2000));
    loop.runFor(50);

    // Cut off in the middle, and no further event comes to ask again
    fake.reply("j/clients", R"([{"address":"0xa","mapp)");
    fake.event("openwindow>>c,1,three,three");
    loop.runFor(150);
    CHECK_EQ(s.windows().size(), 2u); // what was known stays
    fake.windows(false);
    CHECK(loop.runUntil([&] { return s.windows().size() == 1; }, 2000));

    // One that stays broken is not asked without end
    fake.reply("j/clients", "nonsense");
    fake.event("closewindow>>a");
    loop.runFor(4000); // 100 + 200 + 400 + 800 + 1600 ms
    loop.resetCounters();
    loop.runFor(500);
    CHECK_EQ(loop.wakeups(), 0u);
    // The next event asks again
    fake.windows(true);
    fake.event("openwindow>>b,1,two,two");
    CHECK(loop.runUntil([&] { return s.windows().size() == 2; }, 2000));
}

// What an event says has to be announced, also where the refresh after it finds nothing new
TEST(hyprland_urgency_reaches_the_workspaces) {
    FakeHyprland fake;
    fake.windows(true);
    HyprlandService s({.runtimeDir = fake.tmp.path, .signature = "test"});
    EventLoop loop;
    loop.add(s);
    REQUIRE(s.start());
    REQUIRE(loop.runUntil([&] { return s.ready(); }, 2000));
    loop.runFor(50);
    bool urgent = false;
    s.changed.connect([&] { urgent = s.userWorkspaces()[0].urgent; });

    fake.event("urgent>>b");
    CHECK(loop.runUntil([&] { return urgent; }, 1000));
    // Focusing it ends that. The answer to j/clients is the same as before.
    fake.event("activewindowv2>>b");
    CHECK(loop.runUntil([&] { return !urgent; }, 1000));
    loop.runFor(50);
    CHECK(!s.userWorkspaces()[0].urgent);
    CHECK(!s.window("0xb")->urgent);

    // A window asks for attention before it was ever read
    fake.windows(false);
    fake.event("closewindow>>b");
    CHECK(loop.runUntil([&] { return s.windows().size() == 1; }, 1000));
    loop.runFor(50);
    fake.windows(true);
    fake.event("openwindow>>b,1,two,two\nurgent>>b");
    CHECK(loop.runUntil([&] { return s.window("0xb") && s.window("0xb")->urgent && urgent; }, 1000));
    // and one that closes again without having been read leaves nothing behind for the next at its address
    fake.windows(false);
    fake.event("closewindow>>b\nurgent>>b\nclosewindow>>b");
    loop.runFor(50);
    fake.windows(true);
    fake.event("openwindow>>b,1,two,two");
    CHECK(loop.runUntil([&] { return s.window("0xb") != nullptr; }, 1000));
    CHECK(!s.window("0xb")->urgent);
}

TEST(hyprland_titles_that_change_during_a_refresh) {
    FakeHyprland fake;
    fake.windows(true);
    HyprlandService s({.runtimeDir = fake.tmp.path, .signature = "test"});
    EventLoop loop;
    loop.add(s);
    REQUIRE(s.start());
    REQUIRE(loop.runUntil([&] { return s.ready(); }, 2000));
    loop.runFor(50);
    const auto titled = [](const std::string& title) {
        return R"([{"address":"0xa","mapped":true,"class":"one","title":")" + title
            + R"(","workspace":{"id":1,"name":"1"},"focusHistoryID":0}])";
    };

    // Hyprland has answered with the old title, and the event about the new one is read before that answer
    fake.reply("j/clients", titled("old"));
    fake.hold();
    fake.event("openwindow>>c,1,three,three");
    REQUIRE(loop.runUntil([&] { return fake.held(); }, 1000));
    fake.event("windowtitlev2>>a,new, with a comma");
    CHECK(loop.runUntil([&] { return s.window("0xa")->title == "new, with a comma"; }, 1000));
    fake.reply("j/clients", titled("new, with a comma"));
    fake.release();
    loop.runFor(200);
    CHECK_EQ(s.window("0xa")->title, "new, with a comma");

    // The same for a window that is not known yet
    fake.reply("j/clients", "[]");
    fake.event("closewindow>>a");
    loop.runFor(50);
    fake.reply("j/clients", titled("old"));
    fake.hold();
    fake.event("openwindow>>a,1,one,old");
    REQUIRE(loop.runUntil([&] { return fake.held(); }, 1000));
    fake.event("windowtitlev2>>a,new");
    loop.runFor(30);
    fake.reply("j/clients", titled("new"));
    fake.release();
    CHECK(loop.runUntil([&] { return s.window("0xa") && s.window("0xa")->title == "new"; }, 1000));
}

TEST(hyprland_changes_without_a_window_event) {
    FakeHyprland fake;
    fake.windows(true);
    HyprlandService s({.runtimeDir = fake.tmp.path, .signature = "test"});
    EventLoop loop;
    loop.add(s);
    REQUIRE(s.start());
    REQUIRE(loop.runUntil([&] { return s.ready(); }, 2000));
    loop.runFor(50);
    std::string layout;
    int changes = 0;
    s.changed.connect([&] { changes++; layout = s.layout(); });

    // The layout alone
    CHECK_EQ(s.layout(), "dwindle");
    fake.reply("j/getoption general:layout", R"({"str":"scrolling"})");
    fake.event("configreloaded>>");
    CHECK(loop.runUntil([&] { return layout == "scrolling"; }, 1000));
    // One that Hyprland refuses is shown for a moment and taken back
    std::string failure;
    s.actionFailed.connect([&](const std::string& e) { failure = e; });
    s.setLayout("monocle");
    CHECK(loop.runUntil([&] { return layout == "monocle"; }, 1000));
    CHECK(loop.runUntil([&] { return layout == "scrolling"; }, 1000));
    CHECK_EQ(failure, "unknown request");

    // The focused window gets another class: Hyprland says so only with its focus
    loop.runFor(50);
    fake.reply("j/clients", R"([{"address":"0xa","mapped":true,"class":"renamed","workspace":{"id":1,"name":"1"},"focusHistoryID":0}])");
    fake.event("activewindow>>renamed,title\nactivewindowv2>>a");
    CHECK(loop.runUntil([&] { return s.window("0xa")->appClass == "renamed"; }, 1000));
    // while its title, which comes the same way, costs no refresh
    loop.runFor(50);
    const int before = changes, asked = fake.asked;
    fake.event("windowtitlev2>>a,t2\nactivewindow>>renamed,t2\nactivewindowv2>>a");
    loop.runFor(100);
    CHECK_EQ(changes, before + 1);
    CHECK_EQ(fake.asked.load(), asked);

    // A workspace changes its number
    fake.reply("j/workspaces", R"([{"id":92,"name":"92","monitor":"eDP-1"}])");
    fake.event("changeworkspaceid>>1,92");
    CHECK(loop.runUntil([&] { return s.agentSpaces().size() == 1; }, 1000));

    // update() reads everything, also while a smaller refresh is already on its way
    fake.reply("j/monitors", R"([{"id":0,"name":"eDP-1","width":1920,"height":1200,"scale":2,"focused":true,"activeWorkspace":{"id":1,"name":"1"}}])");
    fake.event("pin>>a,1");
    s.event.connect([&](const std::string& name, const std::string&) { if (name == "pin") s.update(); });
    CHECK(loop.runUntil([&] { return s.monitors()[0].scale == 2; }, 1000));
}

TEST(hyprland_addresses) {
    FakeHyprland fake;
    fake.reply("j/clients", R"([{"address":"0x55f4abcdef01","mapped":true,"class":"one","workspace":{"id":1,"name":"1"},"focusHistoryID":0}])");
    HyprlandService s({.runtimeDir = fake.tmp.path, .signature = "test"});
    EventLoop loop;
    loop.add(s);
    REQUIRE(s.start());
    REQUIRE(loop.runUntil([&] { return s.ready(); }, 2000));
    for (const char* same : {"0x55f4abcdef01", "55f4abcdef01", "0x55F4ABCDEF01", "0X55f4abcdef01"}) CHECK(s.window(same));
    for (const char* none : {"", "0x", "0x55f4abcdef0", "55f4abcdef01\"", "0x0x55f4abcdef01", "0x1234567890abcdef0"}) CHECK(!s.window(none));
}

// The scratchpad is over its workspace, which is the one Hyprland reports as active
TEST(hyprland_focus_on_a_special_workspace_at_the_start) {
    FakeHyprland fake;
    fake.reply("j/monitors", R"([{"id":0,"name":"eDP-1","width":1920,"height":1200,"scale":1.5,"focused":true,)"
                             R"("activeWorkspace":{"id":1,"name":"1"},"specialWorkspace":{"id":-99,"name":"special:special"}}])");
    fake.reply("j/clients", R"([{"address":"0xa","mapped":true,"class":"one","workspace":{"id":-99,"name":"special:special"},"focusHistoryID":0}])");
    HyprlandService s({.runtimeDir = fake.tmp.path, .signature = "test"});
    EventLoop loop;
    loop.add(s);
    REQUIRE(s.start());
    REQUIRE(loop.runUntil([&] { return s.ready(); }, 2000));
    REQUIRE(s.activeWindow() != nullptr);
    CHECK_EQ(s.activeWindow()->address, "0xa");
}

// 2000 events at once: few refreshes, and the last state is the one that stays
TEST(hyprland_event_storm_and_reconnect) {
    FakeHyprland fake;
    fake.windows(true);
    HyprlandService s({.runtimeDir = fake.tmp.path, .signature = "test"});
    EventLoop loop;
    loop.add(s);
    REQUIRE(s.start());
    REQUIRE(loop.runUntil([&] { return s.ready(); }, 2000));
    loop.runFor(50);
    const int asked = fake.asked;
    std::string storm;
    for (int i = 0; i < 250; i++)
        storm += "openwindow>>c,1,three,three\nmovewindowv2>>c,2,2\nactivewindowv2>>c\nfullscreen>>1\n"
                 "changefloatingmode>>b,1\nworkspacev2>>2,2\nminimized>>c,1\nclosewindow>>c\n";
    fake.windows(true, true);
    fake.event(storm + "changefloatingmode>>b,1\nactivewindowv2>>b");
    CHECK(loop.runUntil([&] { return s.activeWindow() && s.activeWindow()->address == "0xb"; }, 3000));
    loop.runFor(150);
    std::cout << "    " << fake.asked - asked << " requests for 2002 events\n";
    CHECK(fake.asked - asked < 60);
    CHECK(s.window("0xb")->floating);
    CHECK_EQ(s.windows().size(), 2u);

    // The connection breaks in the middle of a line; what happened meanwhile is read afterwards
    bool lost = false, back = false;
    s.changed.connect([&] { s.ready() ? back = lost : lost = true; });
    fake.windows(false);
    fake.cut("closewind");
    CHECK(loop.runUntil([&] { return back; }, 3000));
    CHECK(lost);
    CHECK_EQ(s.windows().size(), 1u);
    CHECK_EQ(s.activeWindow()->address, "0xa");
    fake.windows(true);
    fake.event("openwindow>>b,1,two,two");
    CHECK(loop.runUntil([&] { return s.windows().size() == 2; }, 1000));
}

TEST(notification_plain_text) {
    const auto plain = NotificationService::plainText;
    CHECK_EQ(plain("<b>굵게</b> &amp; <i>x</i>"), "굵게 & x");
    CHECK_EQ(plain("<a href=\"https://e.org\">link</a><br/>next"), "link\nnext");
    CHECK_EQ(plain("a < b && c > d"), "a < b && c > d");
    CHECK_EQ(plain("<unknown> &bogus; <"), "<unknown> &bogus; <");
    CHECK_EQ(plain("&lt;b&gt;"), "<b>"); // decoded once, not stripped
    // Took seconds when each of them searched the rest of the text
    const int64_t before = nowMs();
    const std::string open(1 << 20, '<');
    CHECK_EQ(plain(open).size(), open.size());
    CHECK_EQ(plain(open + ">").size(), open.size() + 1);
    CHECK(nowMs() - before < 1000);
}

int main(int argc, char** argv) { return check::runAll(argc, argv); }
