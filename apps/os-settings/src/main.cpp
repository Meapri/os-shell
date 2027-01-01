#include "Options.h"
#include "OwnTitleBar.h"
#include "SettingsView.h"
#include "SingleInstance.h"
#include "UiUiLinux/IprVulkanSurfaceBackend.h"
#include "UiUiLinux/WaylandApp.h"
#include <signal.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <unistd.h>
#include <chrono>
#include <iostream>

namespace {
using namespace uiui;
using namespace uiui::wayland;

auto now() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

// --stats is a read-only view of the same state and control geometry the window actually uses.
void report(const std::string &command, WaylandApp &app, LinuxHost &host, settings::SettingsView &root,
            const Model &model) {
    if (command == "quit") app.quit();
    if (command == "controls") root.printTargets();
    if (command == "stats") {
        auto stats = host.surface().stats();
        std::cout << "stats presents=" << stats.presents << " updates=" << stats.updates
                  << " wakeups=" << app.loop().stats().wakeups << "\n";
    }
    if (command == "state") {
        auto size = host.surface().size();
        std::cout << "state section=" << infoOf(root.current()).id << " dark=" << model.dark()
                  << " size=" << size.width << "x" << size.height;
        const auto &scan = model.scan;
        if (scan.open()) {
            using Phase = LumenIdScan::Phase;
            const char *phase = scan.phase == Phase::Authorizing ? "authorizing" :
                                scan.phase == Phase::Scanning ? "scanning" :
                                scan.phase == Phase::Done ? "done" : "failed";
            std::cout << " scan=" << phase << " step=" << scan.step << "/" << scan.total
                      << " face=" << bool(scan.face) << " " << scan.message;
        }
        std::cout << "\n";
    }
    std::cout.flush();
}

// SIGTERM and its like close the window as its button does. Ended by the signal itself, the app would leave behind the
// programs it listens to, which notice nothing until they next have something to say.
class Signals {
    public:
    Signals() {
        sigemptyset(&set_);
        for (const int signal : {SIGTERM, SIGINT, SIGHUP}) sigaddset(&set_, signal);
        // Before the first thread, which takes the mask over
        pthread_sigmask(SIG_BLOCK, &set_, nullptr);
        fd_ = signalfd(-1, &set_, SFD_CLOEXEC | SFD_NONBLOCK);
        if (fd_ < 0) release();
    }
    ~Signals() {
        if (fd_ >= 0) ::close(fd_);
    }
    Signals(const Signals &) = delete;
    Signals &operator=(const Signals &) = delete;
    int fd() const { return fd_; }
    // The next one ends the app at once, should it hang on its way out
    void release() { pthread_sigmask(SIG_UNBLOCK, &set_, nullptr); }
    void take() {
        signalfd_siginfo info;
        while (read(fd_, &info, sizeof(info)) == ssize_t(sizeof(info))) {}
        release();
    }

    private:
    sigset_t set_;
    int fd_ = -1;
};

int run(const Options &options) {
    SingleInstance instance;
    const auto result = instance.acquire({
        options.toggle ? InstanceCommand::Kind::Quit : InstanceCommand::Kind::Show, options.section});
    if (result == SingleInstance::Result::Delivered) return 0;
    if (result != SingleInstance::Result::Primary) {
        std::cerr << "os-settings: 설정 창에 연결할 수 없습니다.\n";
        return 1;
    }
    Signals signals;
    std::string error;
    auto app = WaylandApp::connect(&error);
    if (!app) {
        std::cerr << "os-settings: " << error << '\n';
        return 1;
    }
    auto &loop = app->loop();
    Model model(loop);
    const auto section = options.section.value_or(Section::Display);
    model.prepareInitial(section, options.dark, app->outputs());
    auto device = IprVulkanSurfaceBackend::createDevice();
    if (!device) {
        std::cerr << "os-settings: Vulkan 장치를 열 수 없습니다.\n";
        return 1;
    }
    std::shared_ptr<settings::SettingsView> root;
    ToplevelConfig config;
    config.appId = "os-settings";
    config.title = "설정";
    config.size = {880, 600};
    config.minimumSize = {760, 480};
    auto host = LinuxHost::createWindow(*app, config, std::make_unique<OwnTitleBarOutput>(device), [&] {
        root = settings::SettingsView::create(model, section);
        return root;
    });
    // The socket goes first: from here on a launch opens the next window, however long this one takes to go
    auto close = [&] {
        instance.close();
        app->quit();
    };
    host->setCloseHandler(close);
    host->setKeyHandler([&](const auto &key) { return root->handleKey(key); });
    root->attach(*host, close);
    model.changed = [&] { root->refresh(); };
    model.scanChanged = [&] { root->updateScan(); };
    instance.onCommand = [&](const InstanceCommand &command) {
        if (command.kind == InstanceCommand::Kind::Quit) {
            close();
            return;
        }
        if (command.kind != InstanceCommand::Kind::Show) return;
        if (command.section) root->show(*command.section);
        for (const auto &window : model.hyprland.windows()) {
            if (window.pid == getpid() && window.appClass == config.appId) {
                model.hyprland.focusWindow(window.address);
                break;
            }
        }
    };
    auto ipc = loop.watch(instance.fd(), EPOLLIN, [&](auto) { instance.dispatch(); });
    std::unique_ptr<EventLoop::Watch> ending;
    if (signals.fd() >= 0) ending = loop.watch(signals.fd(), EPOLLIN, [&](auto) {
        signals.take();
        close();
    });
    std::string lines;
    std::unique_ptr<EventLoop::Watch> probe;
    if (options.stats) {
        probe = loop.watch(STDIN_FILENO, EPOLLIN, [&](auto) {
            char buffer[1024];
            const auto n = read(STDIN_FILENO, buffer, sizeof(buffer));
            if (n <= 0) {
                probe.reset();
                return;
            }
            lines.append(buffer, n);
            for (auto end = lines.find('\n'); end != lines.npos; end = lines.find('\n')) {
                report(lines.substr(0, end), *app, *host, *root, model);
                lines.erase(0, end + 1);
            }
            if (lines.size() > 4096) lines.clear();
        });
        std::cout << "ready " << now() << std::endl;
    }
    host->show();
    // Never launch the desktop services on the first-frame path. The render loop has a
    // guaranteed first commit, so it can sleep on Wayland instead of polling a timer.
    while (!loop.isQuitting() && host->isShown() && !host->surface().stats().presents) loop.iterate();
    // run() would forget that it has been told to quit before it began
    const bool closedEarly = loop.isQuitting();
    if (!closedEarly && host->surface().stats().presents) {
        if (options.stats) std::cout << "presented " << now() << std::endl;
        model.startDeferred();
        root->refresh();
    }
    const int code = closedEarly ? 0 : app->run();
    ipc.reset();
    instance.close();
    model.scanChanged = {};
    model.changed = {};
    if (model.scan.open()) model.closeScan();
    return code;
}
} // namespace

int main(int argc, char **argv) try {
    std::string error;
    const auto options = Options::parse(argc, argv, error);
    if (!options) {
        std::cerr << error << "\n" << kUsage;
        return 2;
    }
    if (options->help) {
        std::cout << kUsage;
        return 0;
    }
    return run(*options);
} catch (const std::exception &error) {
    std::cerr << "os-settings: " << error.what() << '\n';
    return 1;
}
