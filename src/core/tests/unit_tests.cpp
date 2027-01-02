// Everything that needs no compositor. Nothing here reaches the desktop: the tools SystemControlService runs
// are scripts, and the socket is in a scratch directory.
#include "Scene/ImageContent.h"
#include "check.hpp"
#include "os_services/paths.hpp"
#include "os_shell/core/cover_image.hpp"
#include "os_shell/core/edge_bubbles_panel.hpp"
#include "os_shell/core/ipc_server.hpp"
#include "os_shell/core/osd_panel.hpp"
#include "os_shell/core/shell_commands.hpp"
#include "os_shell/core/snap_preview_panel.hpp"
#include "os_shell/core/ui_helpers.hpp"
#include "os_shell/core/wallpaper_panel.hpp"
#include "os_shell/core/window_corner_controls.hpp"

#include "../../daemon/click_catcher.hpp" // what needs no compositor is in the header

#include <fcntl.h>
#include <spawn.h>
#include <sys/epoll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <set>
#include <thread>

using namespace os_shell;
using namespace os_shell::core;
using uiui::wayland::EventLoop;
using uiui::wayland::Rect;

namespace uiui::wayland {
static std::ostream &operator<<(std::ostream &out, const Rect &r) {
    return out << r.x << "," << r.y << " " << r.width << "x" << r.height;
}
} // namespace uiui::wayland

namespace {

using Clock = std::chrono::steady_clock;

struct CtlResult {
    int status = -1;
    std::string out;
};

// Runs os-shell-ctl beside the loop that answers it
CtlResult ctl(EventLoop &loop, const std::string &arguments) {
    CtlResult result;
    std::atomic<bool> done = false;
    std::thread client([&] {
        FILE *pipe = popen((std::string(OS_SHELL_CTL) + " " + arguments + " 2>&1").c_str(), "r");
        char buffer[4096];
        while (const size_t size = fread(buffer, 1, sizeof(buffer), pipe)) result.out.append(buffer, size);
        const int status = pclose(pipe);
        result.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        done = true;
        loop.post([] {});
    });
    while (!done) loop.iterate(std::chrono::seconds(5));
    client.join();
    if (!result.out.empty() && result.out.back() == '\n') result.out.pop_back();
    return result;
}

struct FakeTools {
    check::TempDir tmp;
    std::string oldPath = getenv("PATH");
    FakeTools() {
        const std::string sh = "#!/bin/sh\n", log = "echo \"$(basename $0) $*\" >> " + tmp.path + "/log\n";
        tmp.write("bin/wpctl", sh + "case $1 in get-volume) cat " + tmp.path + "/vol;; set-volume) " + log
                                   + "echo \"Volume: $3\" > " + tmp.path + "/vol;; *) " + log + ";; esac\n", true);
        tmp.write("bin/pactl", sh + "exec sleep 1000\n", true);
        tmp.write("bin/brightnessctl", sh + log, true);
        tmp.write("bin/nmcli", sh, true);
        tmp.write("bin/system-theme", sh + log, true);
        tmp.write("vol", "Volume: 0.40\n");
        tmp.write("state/system-theme", "light\n");
        for (const char *file : {"brightness", "actual_brightness"}) tmp.write(std::string("sys/backlight/x/") + file, "50\n");
        tmp.write("sys/backlight/x/max_brightness", "100\n");
        setenv("PATH", (tmp.path + "/bin:" + oldPath).c_str(), 1);
    }
    ~FakeTools() { setenv("PATH", oldPath.c_str(), 1); }
    os_services::SystemControlService::Options options() const {
        os_services::SystemControlService::Options out;
        out.sysfs = tmp.path + "/sys";
        out.stateDir = tmp.path + "/state";
        out.runtimeDir = tmp.path;
        out.binDir = tmp.path + "/bin";
        out.systemBus = false;
        out.watchIme = false;
        return out;
    }
};

// A shell without panels: every action is written down
struct FakeShell {
    EventLoop loop;
    check::TempDir tmp;
    ShellServices services;
    ShellActions actions;
    std::vector<std::string> log;
    std::set<PanelId> open;
    std::unique_ptr<ShellCommands> commands;
    std::unique_ptr<IpcServer> server;

    FakeShell() {
        actions.togglePanel = [this](PanelId id) { log.push_back("toggle " + std::to_string(int(id))); };
        actions.closeAllPopups = [this] { log.push_back("close all"); };
        actions.openSettings = [this] { log.push_back("settings"); };
        actions.openStartMenu = [this](bool all) { log.push_back(all ? "start all" : "start"); };
        actions.openOverview = [this](bool all) { log.push_back(all ? "overview all" : "overview"); };
        actions.openSpatialRing = [this](int x, int y) {
            log.push_back("ring " + std::to_string(x) + " " + std::to_string(y));
        };
        actions.showOsd = [this](const std::string &symbol, const std::string &, double value, bool muted) {
            log.push_back("osd " + symbol + " " + std::to_string(int(value * 100 + 0.5)) + (muted ? " muted" : ""));
        };
        actions.setSnapPreview = [this](const std::string &zone) { log.push_back("snap " + zone); };
        commands = std::make_unique<ShellCommands>(
            services, actions,
            ShellCommands::Hooks{
                .quit = [this] { log.push_back("quit"); },
                .reloadTheme = [this] { log.push_back("theme"); },
                .isPanelOpen = [this](PanelId id) { return open.contains(id); },
                .peekBar = [this](std::chrono::milliseconds ms) { log.push_back("peek " + std::to_string(ms.count())); },
                .revealDesktop = [this](bool prepare) { log.push_back(prepare ? "prepare reveal" : "reveal"); },
                .concealDesktop = [this] { log.push_back("conceal"); },
            }
        );
        server = std::make_unique<IpcServer>(loop, [this](const auto &words) { return commands->run(words); });
        setenv("OS_SHELL_SOCKET", (tmp.path + "/shell.sock").c_str(), 1);
        std::string error;
        if (!server->start({}, &error)) check::report(false, __FILE__, __LINE__, error);
    }
    ~FakeShell() { unsetenv("OS_SHELL_SOCKET"); }

    // What the command did, in one line
    std::string did(const std::string &line, int status = 0) {
        log.clear();
        const auto result = ctl(loop, line);
        check::report(result.status == status, __FILE__, __LINE__, line + " -> " + std::to_string(result.status) + " " + result.out);
        std::string out;
        for (const auto &entry : log) out += (out.empty() ? "" : ", ") + entry;
        return status == 0 && out.empty() ? result.out : status ? result.out : out;
    }
};

} // namespace

TEST(ipc_every_command) {
    FakeTools tools;
    FakeShell shell;
    os_services::SystemControlService system(tools.options());
    const auto watch = shell.loop.watch(system.fd(), EPOLLIN, [&](uint32_t) { system.dispatch(); });
    system.start();
    for (const auto until = Clock::now() + std::chrono::seconds(3); Clock::now() < until && !system.audio().available;) {
        shell.loop.iterate(std::chrono::milliseconds(50));
    }
    REQUIRE(system.audio().available);
    shell.services.system = &system;

    const auto toggled = [](PanelId id) { return "toggle " + std::to_string(int(id)); };
    std::set<std::string> covered;
    const auto expect = [&](const std::string &line, const std::string &effect, int status = 0) {
        covered.insert(line.substr(0, line.find(' ')));
        CHECK_EQ(shell.did(line, status), effect);
    };
    expect("toggleStartMenu", toggled(PanelId::StartMenu));
    expect("toggleLauncher", toggled(PanelId::Launcher));
    expect("toggleAppDrawer", "start all");
    expect("toggleControlCenter", toggled(PanelId::ControlCenter));
    expect("toggleQuickAgent", toggled(PanelId::QuickAgent));
    expect("toggleAgentHub", toggled(PanelId::AgentHub));
    expect("toggleSessionMenu", toggled(PanelId::SessionMenu));
    expect("toggleSettings", "settings");
    expect("openOverview", "overview");
    expect("openOverview all", "overview all");
    expect("openSpatialRing 640 -12", "ring 640 -12");
    for (const char *zone : {"left", "right", "top-left", "top-right", "bottom-left", "bottom-right", "maximize", "center",
                             "bubble", "top", "none"}) {
        expect(std::string("setSnapPreview ") + zone, std::string("snap ") + zone);
    }
    expect("peekBar", "peek 2000");
    expect("revealDesktop prepare", "prepare reveal");
    expect("revealDesktop", "reveal");
    expect("concealDesktop", "conceal");
    expect("volumeUp", "osd speaker.wave.2.fill 45");
    expect("volumeUp", "osd speaker.wave.2.fill 50");
    expect("volumeDown", "osd speaker.wave.2.fill 45");
    expect("volumeMute", "osd speaker.slash.fill 45 muted");
    expect("volumeUp", "osd speaker.wave.2.fill 50"); // unmutes
    expect("brightnessUp", "osd sun.max.fill 55");
    expect("brightnessUp", "osd sun.max.fill 60"); // builds on the press before it
    expect("brightnessDown", "osd sun.max.fill 55");
    expect("reloadTheme", "theme");
    expect("ping", "pong");
    expect("quit", "quit");
    expect("toggleExpose", "overview");
    expect("openAppDrawer", "start all");
    expect("closeAppDrawer", "ok"); // nothing is open
    shell.open = {PanelId::StartMenu, PanelId::Overview};
    expect("toggleAppDrawer", toggled(PanelId::StartMenu));
    expect("closeAppDrawer", toggled(PanelId::StartMenu));
    expect("toggleExpose", toggled(PanelId::Overview));

    const auto status = os_services::Json::parse(shell.did("status"));
    REQUIRE(status);
    covered.insert("status");
    CHECK_EQ((*status)["theme"].string(), "light");
    CHECK_EQ((*status)["pid"].integer(), int64_t(getpid()));
    CHECK_EQ((*status)["open"].items().size(), size_t(2));

    // Their services are missing: refused, with a reason and a status. The nested test runs them for real.
    for (const char *name : {"toggleActiveFloat", "cycleWindowWidth", "parkActiveToBubble", "popLastBubble",
                             "toggleShowDesktop", "syncWindows"}) {
        expect(name, "error Hyprland is not available", 1);
    }
    for (const char *name : {"mediaToggle", "mediaNext", "mediaPrev"}) {
        expect(name, "error media control is not available", 1);
    }
    for (const auto &command : kIpcCommands) {
        if (!covered.contains(std::string(command.name))) CHECK_EQ(std::string(command.name), std::string("covered"));
    }
    std::cout << "    " << covered.size() << " commands through os-shell-ctl" << std::endl;
}

TEST(ipc_peek_bar) {
    FakeShell shell;
    CHECK_EQ(shell.did("peekBar"), "peek 2000"); // what `os-ctl ui peek-bar` sends
    CHECK_EQ(shell.did("peekBar 750"), "peek 750");
    CHECK_EQ(shell.did("peekBar 750.9"), "peek 750");
    CHECK_EQ(shell.did("peekBar 200"), "peek 200");
    CHECK_EQ(shell.did("peekBar 15000"), "peek 15000");
    // Clamped, however far off
    for (const char *ms : {"199", "0", "-5", "-1e300"}) CHECK_EQ(shell.did(std::string("peekBar ") + ms), "peek 200");
    for (const char *ms : {"15001", "3000000000", "1e300"}) CHECK_EQ(shell.did(std::string("peekBar ") + ms), "peek 15000");
    for (const char *ms : {"soon", "2s", "nan", "inf", "1 2"}) {
        CHECK_EQ(shell.did(std::string("peekBar ") + ms, 1), "error usage: peekBar [ms]");
        CHECK(shell.log.empty());
    }
    const auto help = ctl(shell.loop, "--help");
    CHECK_EQ(help.status, 0);
    CHECK(help.out.find("\n  peekBar [ms]\n") != std::string::npos);

    // A shell without a bar says so. os-ctl takes only "unknown command" for a version that cannot do it.
    ShellCommands bare(shell.services, shell.actions, {});
    const auto reply = bare.run({"peekBar"});
    CHECK(!reply.ok);
    CHECK_EQ(reply.text, "the bar is not available");
}

TEST(ipc_refuses_nonsense) {
    FakeShell shell;
    CHECK_EQ(shell.did("nope", 1), "error unknown command: nope");
    CHECK_EQ(shell.did("openSpatialRing 1", 1), "error usage: openSpatialRing <x> <y>");
    CHECK_EQ(shell.did("openSpatialRing 1 2x", 1), "error usage: openSpatialRing <x> <y>");
    CHECK_EQ(shell.did("ping now", 1), "error usage: ping");
    CHECK_EQ(shell.did("setSnapPreview middle", 1), "error unknown zone: middle");
    CHECK_EQ(shell.did("openOverview some", 1), "error usage: openOverview [all]");
    CHECK_EQ(ctl(shell.loop, "").status, 2);
    CHECK_EQ(ctl(shell.loop, "'two words'").status, 2);
    CHECK_EQ(ctl(shell.loop, "--help").status, 0);
    CHECK_EQ(shell.server->respond(""), "error empty request\n");
    shell.actions.openSettings = {};
    CHECK_EQ(shell.did("toggleSettings", 1), "error the settings app is not available");
    shell.server->stop();
    CHECK_EQ(ctl(shell.loop, "ping").status, 3);
}

TEST(ipc_socket) {
    FakeShell shell;
    const std::string path = shell.server->path();
    struct stat info{};
    REQUIRE(stat(path.c_str(), &info) == 0);
    CHECK_EQ(int(info.st_mode & 0777), 0600);

    // A second shell does not take over a living one, and does not take its socket away either
    std::string error;
    {
        IpcServer second(shell.loop, {});
        CHECK(!second.start(path, &error));
        CHECK(error.find("already listens") != std::string::npos);
    }
    CHECK_EQ(shell.did("ping"), "pong");

    const auto dial = [&] {
        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::copy(path.begin(), path.end(), address.sun_path);
        CHECK(connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0);
        return fd;
    };
    const auto settle = [&] {
        for (int i = 0; i < 4; ++i) shell.loop.iterate(std::chrono::milliseconds(5));
    };
    const auto receive = [](int fd) {
        char buffer[256];
        const ssize_t size = recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
        return size > 0 ? std::string(buffer, size_t(size)) : std::string();
    };
    // In pieces
    const int slow = dial();
    CHECK(send(slow, "pi", 2, 0) == 2);
    settle();
    CHECK_EQ(receive(slow), "");
    CHECK(send(slow, "ng\n", 3, 0) == 3);
    settle();
    CHECK_EQ(receive(slow), "ok pong\n");
    close(slow);
    // Without a newline
    const int bare = dial();
    CHECK(send(bare, "ping", 4, 0) == 4);
    shutdown(bare, SHUT_WR);
    settle();
    CHECK_EQ(receive(bare), "ok pong\n");
    close(bare);
    // Endless
    const int flood = dial();
    const std::string junk(kMaxIpcRequest + 100, 'x');
    CHECK(send(flood, junk.data(), junk.size(), 0) == ssize_t(junk.size()));
    settle();
    CHECK_EQ(receive(flood), "error the request is too long\n");
    close(flood);
    // Silent ones neither cause wakeups nor keep others out
    std::vector<int> silent;
    for (int i = 0; i < 100; ++i) {
        silent.push_back(dial());
        shell.loop.iterate(std::chrono::milliseconds(2));
    }
    settle();
    const auto before = shell.loop.stats().busyPasses;
    shell.loop.iterate(std::chrono::milliseconds(100));
    CHECK_EQ(shell.loop.stats().busyPasses, before);
    CHECK_EQ(shell.did("ping"), "pong");
    for (const int fd : silent) close(fd);
    settle();

    // A crashed shell leaves its socket behind
    shell.server->stop();
    CHECK(stat(path.c_str(), &info) != 0);
    const int stale = socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::copy(path.begin(), path.end(), address.sun_path);
    CHECK(bind(stale, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0);
    close(stale);
    CHECK(shell.server->start(path, &error));
    CHECK_EQ(shell.did("ping"), "pong");
    // Never something that is not a socket
    shell.tmp.write("file", "precious");
    IpcServer other(shell.loop, {});
    CHECK(!other.start(shell.tmp.path + "/file", &error));
    CHECK_EQ(shell.tmp.read("file"), "precious");
}

TEST(ipc_without_descriptors) {
    FakeShell shell;
    const std::string path = shell.server->path();
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::copy(path.begin(), path.end(), address.sun_path);
    const int client = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    // No number left for the connection
    rlimit before{};
    getrlimit(RLIMIT_NOFILE, &before);
    std::vector<int> taken;
    for (int fd; (fd = open("/dev/null", O_RDONLY | O_CLOEXEC)) >= 0;) {
        taken.push_back(fd);
        if (taken.size() < 64) continue;
        const rlimit tight{rlim_t(fd) + 1, before.rlim_max};
        setrlimit(RLIMIT_NOFILE, &tight);
        break;
    }
    CHECK(open("/dev/null", O_RDONLY | O_CLOEXEC) < 0 && errno == EMFILE);
    CHECK(connect(client, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0);
    for (int i = 0; i < 4; ++i) shell.loop.iterate(std::chrono::milliseconds(5));
    // Turned away at once, and not a reason to spin
    char byte;
    CHECK(recv(client, &byte, 1, MSG_DONTWAIT) == 0);
    const auto passes = shell.loop.stats().busyPasses;
    shell.loop.iterate(std::chrono::milliseconds(100));
    CHECK_EQ(shell.loop.stats().busyPasses, passes);
    setrlimit(RLIMIT_NOFILE, &before);
    for (const int fd : taken) close(fd);
    close(client);
    CHECK_EQ(shell.did("ping"), "pong");
}

TEST(ipc_latency) {
    FakeShell shell;
    std::atomic<bool> done = false;
    std::vector<double> times;
    int answered = 0;
    std::thread clients([&] {
        posix_spawn_file_actions_t quiet;
        posix_spawn_file_actions_init(&quiet);
        posix_spawn_file_actions_addopen(&quiet, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
        char name[] = "os-shell-ctl", command[] = "ping";
        char *arguments[] = {name, command, nullptr};
        for (int i = 0; i < 200; ++i) {
            const auto start = Clock::now();
            pid_t child = 0;
            int status = -1;
            if (posix_spawn(&child, OS_SHELL_CTL, &quiet, nullptr, arguments, environ) == 0) waitpid(child, &status, 0);
            times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
            answered += status == 0;
        }
        posix_spawn_file_actions_destroy(&quiet);
        done = true;
        shell.loop.post([] {});
    });
    while (!done) shell.loop.iterate(std::chrono::seconds(5));
    clients.join();
    CHECK_EQ(answered, 200);
    // Whatever else the machine is doing makes some of the batches slow: the best one is the program's own
    double best = 1e9;
    for (size_t batch = 0; batch < times.size(); batch += 40) {
        std::sort(times.begin() + long(batch), times.begin() + long(batch) + 40);
        best = std::min(best, times[batch + 20]);
    }
    std::ranges::sort(times);
    std::printf(
        "    process start to exit: median %.2f ms, in the best batch %.2f ms, 95%% %.2f ms\n", times[100], best, times[190]
    );
    CHECK(best < 2);
}

TEST(rgba_image) {
    const auto pixels = [](const std::shared_ptr<const uiui::Image> &image, size_t width, size_t height) {
        std::vector<uint8_t> out;
        CHECK(image->source()->rasterize(width, height, image->pixelSize(), out));
        return out;
    };
    using Bytes = std::vector<uint8_t>;
    auto image = std::make_shared<os_services::RgbaImage>();
    image->width = 2;
    image->height = 1;
    image->premultiplied = true;
    image->pixels = {10, 20, 30, 255, 40, 50, 60, 128};
    auto out = rgbaImageToUiUi(image, 2);
    REQUIRE(out);
    CHECK_EQ(out->size().width, 1.0);
    CHECK_EQ(out->pixelSize().width, 2.0);
    CHECK(!out->source()->isOpaque());
    CHECK(!out->rendersAsTemplate());
    CHECK(pixels(out, 2, 1) == (Bytes{30, 20, 10, 255, 60, 50, 40, 128}));
    // A larger raster keeps it in its corner
    CHECK(pixels(out, 3, 2) == (Bytes{30, 20, 10, 255, 60, 50, 40, 128, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}));

    image->premultiplied = false;
    image->pixels = {255, 128, 0, 128, 200, 100, 50, 0};
    CHECK(pixels(rgbaImageToUiUi(image), 2, 1) == (Bytes{0, 64, 128, 128, 0, 0, 0, 0}));
    image->pixels = {1, 2, 3, 255, 4, 5, 6, 255};
    CHECK(rgbaImageToUiUi(image)->source()->isOpaque());
    // Colors brighter than their alpha would glow
    image->premultiplied = true;
    image->pixels = {255, 255, 255, 10, 0, 0, 0, 0};
    CHECK(pixels(rgbaImageToUiUi(image), 2, 1) == (Bytes{10, 10, 10, 10, 0, 0, 0, 0}));

    CHECK(!rgbaImageToUiUi(nullptr));
    CHECK(!rgbaImageToUiUi(image, 0));
    image->pixels.resize(4);
    CHECK(!rgbaImageToUiUi(image));
}

TEST(snap_zones) {
    const uiui::wayland::Size screen{1280, 800};
    const auto rect = [&](const char *zone, os_services::Insets reserved = {}) {
        return snapZoneRect(zone, screen, reserved).value_or(Rect{});
    };
    CHECK_EQ(rect("left"), (Rect{0, 0, 640, 800}));
    CHECK_EQ(rect("right"), (Rect{640, 0, 640, 800}));
    CHECK_EQ(rect("top-left"), (Rect{0, 0, 640, 400}));
    CHECK_EQ(rect("top-right"), (Rect{640, 0, 640, 400}));
    CHECK_EQ(rect("bottom-left"), (Rect{0, 400, 640, 400}));
    CHECK_EQ(rect("bottom-right"), (Rect{640, 400, 640, 400}));
    CHECK_EQ(rect("maximize"), (Rect{0, 0, 1280, 800}));
    CHECK_EQ(rect("top"), rect("maximize"));
    CHECK_EQ(rect("center"), (Rect{218, 104, 844, 592}));
    CHECK_EQ(rect("bubble"), (Rect{1208, 310, 64, 180}));
    CHECK_EQ(snapZoneRect("bubble", screen, {}, true)->x, 8.0);
    // With a docked bar; an odd width is split without a gap
    CHECK_EQ(rect("left", {0, 0, 0, 50}), (Rect{0, 0, 640, 750}));
    CHECK_EQ(rect("top-right", {61, 0, 0, 0}), (Rect{671, 0, 609, 400}));
    CHECK_EQ(rect("top-left", {61, 0, 0, 0}), (Rect{61, 0, 610, 400}));
    CHECK(!snapZoneRect("none", screen, {}));
    CHECK(!snapZoneRect("middle", screen, {}));
    CHECK(!snapZoneRect("left", {0, 0}, {}));
    // The glass keeps the margin of all glass; the place of the bubbles has it already
    CHECK_EQ(snapPreviewRect("left", screen, {}).value_or(Rect{}), (Rect{8, 8, 624, 784}));
    CHECK_EQ(snapPreviewRect("maximize", screen, {0, 0, 0, 64}).value_or(Rect{}), (Rect{8, 8, 1264, 720}));
    CHECK_EQ(snapPreviewRect("bubble", screen, {}), snapZoneRect("bubble", screen, {}));
    CHECK(!snapPreviewRect("none", screen, {}));
    CHECK(isSnapPreviewZone("none"));
    CHECK(!isSnapPreviewZone("middle"));
}

// "none" comes from Hyprland's configuration, and reading that again forgets the drag
TEST(snap_preview_ends_with_the_configuration) {
    CHECK(endsSnapPreview("configreloaded"));
    for (const char *event : {"activewindowv2", "focusedmonv2", "movewindowv2", "monitoraddedv2", "workspacev2", ""}) CHECK(!endsSnapPreview(event));
}

// The strip closes up when a window leaves it: what is under the pointer then is another window
TEST(bubbles_take_one_click_of_two) {
    using namespace std::chrono_literals;
    BubbleClicks clicks;
    const auto start = BubbleClicks::Clock::time_point{} + 1h;
    CHECK(clicks.take(start));
    CHECK(!clicks.take(start + 1ms));
    CHECK(!clicks.take(start + 180ms));
    CHECK(!clicks.take(start + BubbleClicks::kRest - 1ms)); // and a refused one does not put it off
    CHECK(clicks.take(start + BubbleClicks::kRest));
    CHECK(!clicks.take(start + BubbleClicks::kRest + 180ms));
    CHECK(BubbleClicks().take(BubbleClicks::Clock::now()));
}

// Which popups need the surface that takes the clicks beside them
TEST(click_catcher) {
    constexpr unsigned menu = 1, control = 4, overview = 64, ring = 128, full = overview | ring;
    CHECK(!ClickCatcher::isNeeded(0, full)); // nothing is open, whatever has happened in between
    CHECK(ClickCatcher::isNeeded(menu, full));
    CHECK(ClickCatcher::isNeeded(menu | overview, full));
    CHECK(!ClickCatcher::isNeeded(overview, full));
    CHECK(!ClickCatcher::isNeeded(ring, full));
    CHECK(ClickCatcher::isNeeded(control, full));

    const uiui::wayland::Size screen{1280, 800};
    const auto takes = [&](const Rect &hole, double x, double y) {
        return std::ranges::count_if(ClickCatcher::around(screen, hole), [&](const Rect &r) {
            return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
        });
    };
    const Rect bar{100, 752, 1000, 40};
    CHECK_EQ(takes(bar, 600, 770), 0);
    for (const auto &[x, y] : {std::pair{600, 751}, {600, 792}, {99, 770}, {1100, 770}, {0, 0}, {1279, 799}}) CHECK_EQ(takes(bar, x, y), 1);
    // No bar on the screen, one that reaches over its edges, and one that is nowhere
    CHECK_EQ(takes({}, 600, 770), 1);
    CHECK_EQ(takes({-20, 752, 1400, 90}, 600, 799), 0);
    CHECK_EQ(takes({-20, 752, 1400, 90}, 600, 751), 1);
    CHECK_EQ(takes({2000, 752, 100, 40}, 600, 770), 1);
    CHECK(ClickCatcher::around({0, 0}, bar).empty());
}

TEST(corner_controls_layout) {
    using Layout = CornerControlsLayout;
    const uiui::wayland::Size screen{1280, 800};
    const auto global = [](const Layout &layout, Rect rect) {
        return Rect{rect.x + layout.surface.x, rect.y + layout.surface.y, rect.width, rect.height};
    };
    const auto within = [](const Rect &outer, const Rect &inner) {
        return inner.x >= outer.x && inner.y >= outer.y && inner.x + inner.width <= outer.x + outer.width &&
               inner.y + inner.height <= outer.y + outer.height;
    };
    const auto all = [&](const Layout &layout) {
        const Rect local{0, 0, layout.surface.width, layout.surface.height};
        return within(local, layout.strip) && within(local, layout.pill) && within(local, layout.popover);
    };
    // The strip ends on the last pixel of the corner
    auto layout = Layout::make({100, 60, 800, 500}, screen, false);
    CHECK_EQ(global(layout, layout.strip), (Rect{780, 60, 120, 10}));
    CHECK_EQ(global(layout, layout.pill), (Rect{790, 66, 106, 30}));
    CHECK_EQ(global(layout, layout.popover), (Rect{684, 102, 212, 164}));
    CHECK(!layout.above && all(layout));
    layout = Layout::make({100, 60, 800, 500}, screen, true);
    CHECK_EQ(global(layout, layout.strip), (Rect{100, 60, 120, 10}));
    CHECK_EQ(global(layout, layout.pill), (Rect{104, 66, 106, 30}));
    CHECK_EQ(global(layout, layout.popover), (Rect{104, 102, 212, 164}));
    CHECK(all(layout));
    // Maximized: into the corners of the screen
    layout = Layout::make({0, 0, 1280, 800}, screen, false);
    CHECK_EQ(global(layout, layout.strip), (Rect{1160, 0, 120, 10}));
    // Low on the screen it opens upward, close to an edge it stays on the screen
    layout = Layout::make({1000, 660, 280, 140}, screen, false);
    CHECK(layout.above && all(layout));
    CHECK_EQ(global(layout, layout.popover), (Rect{1064, 496, 212, 164}));
    CHECK_EQ(global(layout, layout.strip).y, 660.0);
    layout = Layout::make({0, 100, 180, 200}, screen, false);
    CHECK(all(layout));
    CHECK_EQ(global(layout, layout.strip), (Rect{60, 100, 120, 10}));
    CHECK_EQ(global(layout, layout.popover).x, 4.0);
}

TEST(silk) {
    constexpr int kWidth = 1920, kHeight = 1200;
    std::vector<uint8_t> light(size_t(kWidth) * kHeight * 4), dark(light.size());
    const auto start = Clock::now();
    renderSilk(light, kWidth, kHeight, kWidth * 4, true);
    std::printf("    1920x1200 in %.0f ms\n", std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    renderSilk(dark, kWidth, kHeight, kWidth * 4, false);
    const auto mean = [](const std::vector<uint8_t> &pixels) {
        double sum = 0;
        for (size_t i = 0; i < pixels.size(); i += 4) sum += pixels[i] + pixels[i + 1] + pixels[i + 2];
        return sum / double(pixels.size() / 4 * 3);
    };
    CHECK(mean(light) > 140 && mean(light) < 190);
    CHECK(mean(dark) > 20 && mean(dark) < 60);
    bool neutral = true;
    for (const auto *pixels : {&light, &dark}) {
        for (size_t i = 0; i < pixels->size(); i += 4) {
            neutral = neutral && (*pixels)[i] == (*pixels)[i + 1] && (*pixels)[i] == (*pixels)[i + 2];
        }
    }
    CHECK(neutral);
    bool opaque = true;
    for (size_t i = 3; i < light.size(); i += 4) opaque = opaque && light[i] == 255 && dark[i] == 255;
    CHECK(opaque);
    auto again = light;
    renderSilk(again, kWidth, kHeight, kWidth * 4, true);
    CHECK(again == light);
    std::vector<uint8_t> small(16);
    renderSilk(small, 100, 100, 400, true); // too small a buffer is left alone
    CHECK(small == std::vector<uint8_t>(16));
    renderSilk(again, kWidth, kHeight, kWidth * 4, true, .2f); // what black over it would leave, to a rounding
    int off = 0;
    for (size_t i = 0; i < light.size(); i += 4) off = std::max(off, std::abs(int(again[i]) - int(std::lround(light[i] * .8))));
    CHECK(off <= 1);
}

// Pixels as they are
class Drawing final : public ipr::ImageSource {
public:
    template <class Paint> Drawing(int width, int height, const Paint &paint) : width_(width), height_(height) {
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                for (const int value : std::array<int, 4>(paint(x, y))) pixels_.push_back(uint8_t(value));
    }
    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool rasterize(size_t, size_t, ipr::Size, std::vector<uint8_t> &pixels) const override { return pixels = pixels_, true; }

private:
    int width_, height_;
    std::vector<uint8_t> pixels_;
};

TEST(cover) {
    const auto at = [](const std::vector<uint8_t> &pixels, int width, int x, int y) { return &pixels[size_t(y * width + x) * 4]; };
    const Drawing gradient(200, 100, [](int x, int y) { return std::array{x, 2 * y, 40, 255}; });
    std::vector<uint8_t> out(200 * 100 * 4);
    CHECK(renderCover(gradient, out, 200, 100, 800));
    std::vector<uint8_t> same;
    gradient.rasterize(200, 100, {200, 100}, same);
    CHECK(out == same); // its own size: untouched
    // A square of it: all of its height, the middle of its width. Neither stretched nor off by a part of a pixel.
    int off = 0;
    CHECK(renderCover(gradient, out, 50, 50, 200));
    for (int y = 4; y < 46; ++y)
        for (int x = 0; x < 50; ++x) {
            off = std::max(off, std::abs(at(out, 50, x, y)[0] - (50 + 2 * x + 1)));
            off = std::max(off, std::abs(at(out, 50, x, y)[1] - (4 * y + 1)));
        }
    CHECK(off <= 1);
    // Lines finer than a pixel come out as the grey they add up to
    const Drawing lines(400, 400, [](int x, int) { return x % 2 ? std::array{255, 255, 255, 255} : std::array{0, 0, 0, 255}; });
    CHECK(renderCover(lines, out, 50, 50, 200));
    int least = 255, most = 0;
    for (int i = 5; i < 45; ++i) least = std::min<int>(least, at(out, 50, i, 25)[0]), most = std::max<int>(most, at(out, 50, i, 25)[0]);
    CHECK(least >= 126 && most <= 129);
    // Colour never beyond its alpha, also where the curve swings over
    const Drawing cut(40, 40, [](int x, int) { return x < 20 ? std::array{255, 255, 255, 255} : std::array{0, 0, 0, 0}; });
    CHECK(renderCover(cut, out, 90, 90, 360));
    bool valid = true;
    for (size_t i = 0; i < 90 * 90 * 4; i += 4) valid = valid && out[i] <= out[i + 3];
    CHECK(valid);
    CHECK(!renderCover(gradient, std::span(out).first(100), 50, 50, 200));
    CHECK(!renderCover(gradient, out, 0, 50, 200));
}

TEST(own_wallpaper) {
    check::TempDir tmp;
    const auto file = tmp.path + "/wallpaper";
    const auto before = os_services::envOr("OS_SHELL_WALLPAPER", "");
    constexpr int kWidth = 90, kHeight = 60;
    std::vector<uint8_t> out(kWidth * kHeight * 4), silk(out.size());
    renderSilk(silk, kWidth, kHeight, kWidth * 4, true);

    ::setenv("OS_SHELL_WALLPAPER", file.c_str(), 1);
    CHECK(wallpaperFile().empty());
    CHECK(!renderWallpaper(out, kWidth, kHeight, kWidth * 4, true) && out == silk);
    os_services::writeFileAtomic(file, "not a picture");
    CHECK(!renderWallpaper(out, kWidth, kHeight, kWidth * 4, true) && out == silk);

    // 1 x 1, #C86432
    constexpr unsigned char kPng[] = {
        0x89, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 1, 0, 0, 0, 1, 8, 2, 0, 0, 0, 0x90, 0x77, 0x53, 0xDE,
        0, 0, 0, 12, 'I', 'D', 'A', 'T', 0x78, 0x9C, 0x63, 0x38, 0x91, 0x62, 0x04, 0x00, 0x03, 0x56, 0x01, 0x5F, 0xE8, 0x17, 0x84, 0x52, 0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82};
    os_services::writeFileAtomic(file, {reinterpret_cast<const char *>(kPng), sizeof kPng});
    CHECK_EQ(wallpaperFile(), file);
    for (const bool light : {true, false}) {
        CHECK(renderWallpaper(out, kWidth, kHeight, kWidth * 4, light));
        CHECK(out[0] == 50 && out[1] == 100 && out[2] == 200 && out[3] == 255 && std::equal(out.begin() + 4, out.end(), out.begin()));
        CHECK(renderWallpaper(out, kWidth, kHeight, kWidth * 4, light, .2f)); // what black over it leaves
        CHECK(out[0] == 40 && out[1] == 80 && out[2] == 160 && out[3] == 255);
    }
    ::setenv("OS_SHELL_WALLPAPER", "silk", 1);
    CHECK(wallpaperFile().empty());
    before.empty() ? ::unsetenv("OS_SHELL_WALLPAPER") : ::setenv("OS_SHELL_WALLPAPER", before.c_str(), 1);
}

TEST(tones) {
    const auto is = [](uiui::Color (*role)(bool), bool light, float white, float alpha) {
        uiui::TraitCollection traits;
        traits.userInterfaceStyle = light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark;
        const auto c = ink(role).components(traits);
        const auto near = [](float a, float b) { return std::abs(a - b) < .001f; };
        return near(c.red, white) && near(c.green, white) && near(c.blue, white) && near(c.alpha, alpha);
    };
    CHECK(is(tone::ink, true, 0, .70f));
    CHECK(is(tone::ink, false, 1, 1));
    CHECK(is(tone::sub, true, 0, .70f)); // never dimmer than the ink on light glass
    CHECK(is(tone::sub, false, 1, .86f));
    uiui::TraitCollection lightTraits, darkTraits;
    lightTraits.userInterfaceStyle = uiui::UserInterfaceStyle::Light;
    darkTraits.userInterfaceStyle = uiui::UserInterfaceStyle::Dark;
    const auto lightPart = ink(tone::part).components(lightTraits);
    const auto darkPart = ink(tone::part).components(darkTraits);
    CHECK(std::abs(lightPart.alpha - .74f) < .001f);
    CHECK(lightPart.red > 0.f || lightPart.green > 0.f || lightPart.blue > 0.f);
    CHECK(!(lightPart == darkPart));
    CHECK(is(tone::pill, true, 1, .70f));
    CHECK(is(tone::pill, false, 1, .11f));
    CHECK(is(tone::faint, true, 0, .08f));
    CHECK(is(tone::faint, false, 1, .06f));
}

TEST(measures) {
    CHECK_EQ(kBarHeight, 40);
    CHECK_EQ(kScreenMargin, 8);
    CHECK_EQ(kGlassGap, 8);
    CHECK_EQ(OsdPanel::kWidth, 228);
    CHECK_EQ(OsdPanel::kHeight, 40);
    os_services::BarPrefs bar;
    CHECK_EQ(OsdPanel::bottomMargin(bar), 56);
    bar.edge = "top";
    CHECK_EQ(OsdPanel::bottomMargin(bar), 8);
    CHECK_EQ(EdgeBubblesPanel::kBubble, 40);
    CHECK_EQ(EdgeBubblesPanel::kGap, 8);
    CHECK_EQ(EdgeBubblesPanel::kWidth, 56); // a margin on both sides
    CHECK(EdgeBubblesPanel::kHeight >= EdgeBubblesPanel::kSlots * (EdgeBubblesPanel::kBubble + EdgeBubblesPanel::kGap));
}

TEST(glass_card) {
    const auto card = makeCompositorGlassCard(24);
    const auto glass = std::dynamic_pointer_cast<uiui::GlassEffect>(card->effect());
    REQUIRE(glass);
    CHECK(glass->style() == uiui::GlassEffectStyle::Regular);
    CHECK(!glass->tintColor()); // tinted glass would not be the compositor's
    CHECK_EQ(card->effectiveCornerRadius(), 24.0);
    card->setFrame({0, 0, 228, 40});
    card->layoutIfNeeded();
    CHECK_EQ(card->content()->bounds().size.width, 228.0);
    CHECK_EQ(card->content()->bounds().size.height, 40.0);
    const auto label = makeLabel(16, uiui::FontWeight::Semibold);
    card->content()->addSubview(label);
    CHECK(label->traitCollection().vibrancy == uiui::UserInterfaceVibrancy::None);
    CHECK(label->traitCollection().userInterfaceRenderingMode == uiui::UserInterfaceRenderingMode::Standard);
    CHECK_EQ(label->layer()->sublayers().size(), size_t(0)); // the letters alone, nothing around them
}

// White ink has a shadow, black ink has none, and either follows the glass while it turns
TEST(ink_shadow) {
    const auto card = makeCompositorGlassCard(24);
    const auto label = makeLabel(16, uiui::FontWeight::Semibold);
    const auto sign = makeSymbolView();
    const auto picture = std::make_shared<InkImageView>();
    const auto button = PillButton::create(12);
    placeImage(*sign, symbolImage("speaker.wave.2.fill", 19), {30, 24});
    placeImage(*picture, symbolImage("wifi", 19)->withRenderingMode(uiui::ImageRenderingMode::AlwaysOriginal), {60, 24});
    button->setText("1");
    button->setFrame({80, 0, 40, 30});
    for (const auto &view : std::initializer_list<std::shared_ptr<uiui::View>>{label, sign, picture, button}) card->content()->addSubview(view);
    for (const auto style : {uiui::UserInterfaceStyle::Light, uiui::UserInterfaceStyle::Dark, uiui::UserInterfaceStyle::Light}) {
        card->setOverrideUserInterfaceStyle(style);
        card->layoutIfNeeded();
        const float wanted = style == uiui::UserInterfaceStyle::Dark ? kInkShadowOpacity : 0;
        CHECK_EQ(label->layer()->shadowOpacity(), wanted);
        CHECK_EQ(sign->layer()->shadowOpacity(), wanted);
        CHECK_EQ(picture->layer()->shadowOpacity(), 0.f); // no ink
        size_t titles = 0;
        for (const auto &child : button->allSubviews()) {
            if (!std::dynamic_pointer_cast<uiui::Label>(child)) continue;
            ++titles;
            CHECK_EQ(child->layer()->shadowOpacity(), wanted);
        }
        CHECK(titles > 0);
        const auto track = rail(uiui::Color::clear()).components(label->traitCollection());
        CHECK_EQ(track.alpha, style == uiui::UserInterfaceStyle::Dark ? .22f : 0.f);
    }
    card->setOverrideUserInterfaceStyle(uiui::UserInterfaceStyle::Dark);
    CHECK_EQ(label->layer()->shadowRadius(), kInkShadowRadius);
    CHECK(label->layer()->shadowOffset() == (ipr::Point{0, kInkShadowOffset}));
    label->setTextColor(uiui::Color::withWhite(.07f)); // on a white plate
    label->setNeedsLayout();
    label->layoutIfNeeded();
    CHECK_EQ(label->layer()->shadowOpacity(), 0.f);
}

TEST(symbols) {
    const auto view = makeSymbolView();
    placeImage(*view, symbolImage("speaker.wave.2.fill", 19), {30, 24});
    REQUIRE(view->image());
    CHECK(view->image()->rendersAsTemplate());
    CHECK(std::abs(view->center().x - 30) <= .5 && std::abs(view->center().y - 24) <= .5);
    CHECK_EQ(view->layer()->sublayers().size(), size_t(0));
    CHECK(!symbolImage("no.such.symbol", 19));
    placeImage(*view, nullptr, {30, 24});
    CHECK(!view->image());
}

TEST(pill_button) {
    using Fill = PillButton::Fill;
    const auto button = PillButton::create(12);
    button->setFrame({0, 0, 40, 30});
    button->setFillInsets({4, 6, 4, 6});
    uiui::TraitCollection light, dark;
    light.userInterfaceStyle = uiui::UserInterfaceStyle::Light;
    dark.userInterfaceStyle = uiui::UserInterfaceStyle::Dark;
    const auto filling = [&](const uiui::TraitCollection &traits) {
        return button->configuration()->backgroundColor->components(traits);
    };
    CHECK_EQ(filling(light).alpha, 0.f);
    CHECK_EQ(button->layer()->shadowOpacity(), 0.f);
    button->setFill(Fill::Pill);
    CHECK_EQ(filling(light).alpha, .70f);
    CHECK_EQ(filling(dark).alpha, .11f);
    CHECK_EQ(filling(light).red, 1.f);
    CHECK_EQ(button->layer()->shadowOpacity(), .14f);
    CHECK_EQ(button->layer()->shadowRadius(), 3.0);
    CHECK(button->layer()->shadowOffset() == (ipr::Point{0, 1}));
    button->layoutIfNeeded();
    CHECK(button->layer()->shadowPath()); // the shadow of the pill, not of all that takes clicks
    button->setFill(Fill::Faint);
    CHECK_EQ(button->layer()->shadowOpacity(), 0.f);

    int primary = 0;
    button->onPrimary = [&] { ++primary; };
    button->sendActionsForControlEvents(uiui::ControlEvent::TouchUpInside);
    CHECK_EQ(primary, 1);
    button->setText("+4");
    CHECK_EQ(button->configuration()->title.value_or(""), "+4");
    button->setImage(symbolImage("xmark", 14));
    CHECK(button->configuration()->image && !button->configuration()->title);
    button->resetInteraction();
    CHECK(!button->isHovered());
}

int main(int argc, char **argv) {
    return check::runAll(argc, argv);
}
