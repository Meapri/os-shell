// os-lock-sleep [LOCKER]   locks the session before the machine sleeps (lid, power menu, systemctl suspend)
//
// Holds one of logind's "delay" inhibitors. On PrepareForSleep it starts the locker, waits until Hyprland says that
// the session is locked, and lets go: only then does the machine sleep. logind waits InhibitDelayMaxSec (5 s) at
// most, so this can hold up sleep, but never prevent it. In between it sits in one poll() without a timer.
#include <systemd/sd-bus.h>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr const char *kLogin[] = {"org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager"};
constexpr const char *kLocker = "/usr/local/bin/os-lock-boot", *kPlainLocker = "/usr/local/bin/os-lock";
constexpr auto kLongestWait = 4500ms; // less than logind waits
constexpr auto kMakingWay = 500ms;
constexpr auto kFirstFrame = 200ms;   // the lock is on the screen, too, and not the desktop when it wakes up

struct Instance {
    std::string socket, display;
};

std::string environment(const char *name) {
    const char *value = std::getenv(name);
    return value ? value : "";
}

// Hyprland's answer to `hyprctl -j locked`; nothing when it does not answer
std::optional<bool> isLocked(const Instance &instance) {
    sockaddr_un address{};
    if (instance.socket.size() >= sizeof(address.sun_path)) return {};
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return {};
    const timeval limit{0, 500000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, instance.socket.c_str(), instance.socket.size() + 1);
    std::string answer;
    if (::connect(fd, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0 &&
        ::send(fd, "j/locked", 8, MSG_NOSIGNAL) == 8) {
        char buffer[256];
        for (ssize_t size; answer.size() < 4096 && (size = ::recv(fd, buffer, sizeof(buffer), 0)) > 0;) answer.append(buffer, size_t(size));
    }
    ::close(fd);
    if (answer.find("true") != std::string::npos) return true;
    if (answer.find("false") != std::string::npos) return false;
    return {};
}

// The session's Hyprland. After a crash there is a new one, which this process's environment does not know about.
std::optional<Instance> findInstance() {
    const std::string root = environment("XDG_RUNTIME_DIR") + "/hypr/";
    std::vector<std::string> names;
    if (const auto own = environment("HYPRLAND_INSTANCE_SIGNATURE"); !own.empty()) names.push_back(own);
    if (DIR *directory = opendir(root.c_str())) {
        while (const dirent *entry = readdir(directory)) {
            if (entry->d_name[0] != '.' && (names.empty() || names.front() != entry->d_name)) names.emplace_back(entry->d_name);
        }
        closedir(directory);
    }
    for (const auto &name : names) {
        std::ifstream file(root + name + "/hyprland.lock");
        pid_t pid = 0;
        Instance instance{root + name + "/.socket.sock", {}};
        if (file >> pid >> instance.display && pid > 0 && kill(pid, 0) == 0 && isLocked(instance)) return instance;
    }
    return {};
}

pid_t startLocker(const Instance &instance, const char *locker) {
    const pid_t child = fork();
    if (child < 0) std::fprintf(stderr, "os-lock-sleep: cannot start %s: %s\n", locker, std::strerror(errno));
    if (child != 0) return child;
    // The lock outlives this process
    setsid();
    signal(SIGCHLD, SIG_DFL);
    setenv("WAYLAND_DISPLAY", instance.display.c_str(), 1);
    execl(locker, locker, "--before-sleep", nullptr);
    execl(kPlainLocker, kPlainLocker, "--before-sleep", nullptr);
    _exit(127);
}

void lockBeforeSleep(const char *locker) {
    const auto began = Clock::now();
    const auto instance = findInstance();
    if (!instance) {
        std::fprintf(stderr, "os-lock-sleep: no Hyprland to lock\n");
        return;
    }
    if (isLocked(*instance) == true) {
        // Perhaps only just now: Hyprland says so while the desktop still makes way for the lock screen
        std::this_thread::sleep_for(kMakingWay);
        return;
    }
    pid_t child = startLocker(*instance, locker);
    bool again = true;
    while (isLocked(*instance) != true) {
        // Gone, and nothing is locked (nobody has to wait for it: SIGCHLD is ignored). The other one, once.
        if ((child < 0 || (kill(child, 0) < 0 && errno == ESRCH)) && std::exchange(again, false)) {
            std::fprintf(stderr, "os-lock-sleep: %s ended without locking\n", locker);
            child = startLocker(*instance, kPlainLocker);
        }
        if (Clock::now() - began > kLongestWait) {
            std::fprintf(stderr, "os-lock-sleep: NOT locked in time, the machine sleeps anyway\n");
            return;
        }
        std::this_thread::sleep_for(20ms);
    }
    std::this_thread::sleep_for(kFirstFrame);
    std::printf("locked before sleep, in %lld ms\n",
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began).count()));
}

struct State {
    const char *locker;
    int inhibitor = -1;
    int error = 0; // the next sleep would not wait for the lock
};

int inhibit(sd_bus *bus, State &state) {
    if (state.inhibitor >= 0) return 0;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = nullptr;
    int fd = -1;
    int result = sd_bus_call_method(bus, kLogin[0], kLogin[1], kLogin[2], "Inhibit", &error, &reply, "ssss", "sleep", "os-lock",
                                    "Lock the session before sleep", "delay");
    if (result >= 0) result = sd_bus_message_read(reply, "h", &fd);
    if (result >= 0) {
        state.inhibitor = fcntl(fd, F_DUPFD_CLOEXEC, 3); // the message owns the other
        if (state.inhibitor < 0) result = -errno;
    }
    if (result < 0) std::fprintf(stderr, "os-lock-sleep: no inhibitor: %s\n", error.message ? error.message : std::strerror(-result));
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return result;
}

int onPrepareForSleep(sd_bus_message *message, void *data, sd_bus_error *) {
    auto &state = *static_cast<State *>(data);
    int sleeping = 0;
    if (sd_bus_message_read(message, "b", &sleeping) < 0) return 0;
    if (sleeping) {
        lockBeforeSleep(state.locker);
        if (state.inhibitor >= 0) close(state.inhibitor);
        state.inhibitor = -1;
    } else {
        state.error = std::min(inhibit(sd_bus_message_get_bus(message), state), 0);
    }
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    if (argc > 2) {
        std::fprintf(stderr, "usage: os-lock-sleep [LOCKER]\n");
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    signal(SIGCHLD, SIG_IGN); // no zombies
    State state{argc == 2 ? argv[1] : kLocker};
    sd_bus *bus = nullptr;
    int result = sd_bus_open_system(&bus);
    if (result >= 0) result = sd_bus_match_signal(bus, nullptr, kLogin[0], kLogin[1], kLogin[2], "PrepareForSleep", onPrepareForSleep, &state);
    if (result >= 0) result = inhibit(bus, state);
    while (result >= 0) {
        result = sd_bus_process(bus, nullptr);
        if (result == 0) result = sd_bus_wait(bus, UINT64_MAX);
        if (result == -EINTR) result = 0;
        if (state.error < 0) result = state.error;
    }
    std::fprintf(stderr, "os-lock-sleep: %s\n", std::strerror(-result));
    return 1; // systemd starts it again
}
