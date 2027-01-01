#include "os_services/system_control_service.hpp"

#include "os_services/paths.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

namespace os_services {
namespace {

namespace fs = std::filesystem;

constexpr double kPlausibleWatts = 150; // more than any charger or load of these machines
constexpr const char* kSink = "@DEFAULT_AUDIO_SINK@";
constexpr const char* kSource = "@DEFAULT_AUDIO_SOURCE@";
constexpr const char* kProfiles = "org.freedesktop.UPower.PowerProfiles";
constexpr const char* kProfilesPath = "/org/freedesktop/UPower/PowerProfiles";
constexpr const char* kNm = "org.freedesktop.NetworkManager";
constexpr const char* kNmPath = "/org/freedesktop/NetworkManager";

// A watcher that lived this long did not fail to start, so it may be restarted from scratch
constexpr int64_t kHealthyMs = 5000;

constexpr uint8_t kAudioSink = 1 << 0;
constexpr uint8_t kAudioSource = 1 << 1;
constexpr uint8_t kAudioBoth = kAudioSink | kAudioSource;

// Per-instance internal state kept out of the public header to preserve ABI compatibility.
struct SysInternal {
    int64_t maxBrightness = -1;
    bool systemBusOpen = false;
    bool audioInitialized = false;
    uint8_t audioMask = kAudioBoth;
    uint8_t audioWriteMask = 0;
    Reactor::Id batteryTimer = 0;
};

std::mutex gSysMutex;
std::unordered_map<const SystemControlService*, SysInternal> gSysInternal;

SysInternal& sysState(const SystemControlService* self) {
    const std::lock_guard lock(gSysMutex);
    return gSysInternal[self];
}

void dropSysState(const SystemControlService* self) {
    const std::lock_guard lock(gSysMutex);
    gSysInternal.erase(self);
}

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// Tools translate their output ("yes" is "예" under ko_KR)
ProcessOptions plainLocale(int timeoutMs = 15000) {
    ProcessOptions options;
    options.env = {"LC_ALL=C.UTF-8", "LANGUAGE="};
    options.timeoutMs = timeoutMs;
    return options;
}

std::string number(double value) {
    char buffer[32];
    const auto r = std::to_chars(buffer, buffer + sizeof buffer, value, std::chars_format::fixed, 4);
    return {buffer, r.ptr};
}

std::optional<int64_t> parseInt64(std::string_view t) {
    t = trim(t);
    if (t.empty()) return {};
    int64_t value;
    if (const auto r = std::from_chars(t.data(), t.data() + t.size(), value); r.ec == std::errc{}) return value;
    // An unsigned 64-bit value that wrapped below zero
    uint64_t wide;
    if (const auto r = std::from_chars(t.data(), t.data() + t.size(), wide); r.ec == std::errc{}) return int64_t(wide);
    return {};
}

// Zero-allocation single-read helper for small sysfs / state files
std::string_view readSmallAt(int dirFd, const char* name, char* buf, size_t cap) {
    const int fd = openat(dirFd, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    const ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n <= 0) return {};
    return trim(std::string_view(buf, size_t(n)));
}

std::string_view readSmallPath(const std::string& path, char* buf, size_t cap) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    const ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n <= 0) return {};
    return trim(std::string_view(buf, size_t(n)));
}

std::optional<int64_t> readNumberAt(int dirFd, const char* name) {
    char buf[64];
    return parseInt64(readSmallAt(dirFd, name, buf, sizeof buf));
}

std::optional<int64_t> readNumber(const std::string& path) {
    char buf[64];
    return parseInt64(readSmallPath(path, buf, sizeof buf));
}

// "Volume: 0.38 [MUTED]"
bool parseVolume(const ProcessResult& result, double& volume, bool& muted) {
    const std::string_view text = trim(result.out);
    if (!result.ok() || !text.starts_with("Volume:")) return false;
    const std::string_view value = trim(text.substr(7));
    if (std::from_chars(value.data(), value.data() + value.size(), volume).ec != std::errc{}) return false;
    muted = text.find("[MUTED]") != text.npos;
    return true;
}

} // namespace

BatteryPower decodeBatteryPower(int64_t powerNowUw, int64_t voltageNowUv) {
    const double watts = std::fabs(double(powerNowUw)) / 1e6;
    if (watts <= kPlausibleWatts) return {watts, false};
    const double volts = double(voltageNowUv) / 1e6;
    if (volts < 1 || volts > 60) return {};
    // raw = (65.536 A - I) * U, where I is the real current
    double real = 65.536 * volts - watts;
    if (real > -0.5 && real < 0) real = 0; // the voltage moved between the two readings
    if (real < 0 || real > kPlausibleWatts) return {};
    return {real, true};
}

std::optional<int> BatteryState::minutesLeft() const {
    if (!watts || *watts < 0.3) return {};
    double wh;
    if (status == Status::Discharging) wh = energyWh;
    else if (status == Status::Charging) wh = energyFullWh - energyWh;
    else return {};
    const double minutes = wh / *watts * 60;
    return minutes < 0 || minutes > 100 * 60 ? std::nullopt : std::optional(int(std::lround(minutes)));
}

std::string BluetoothState::connectedName() const {
    if (powered)
        for (const BluetoothDevice& d : devices)
            if (d.connected) return d.name.empty() ? "연결됨" : d.name;
    return "";
}

SystemControlService::SystemControlService() : SystemControlService(Options{}) {}

SystemControlService::SystemControlService(Options options)
    : options_(std::move(options)),
      prefs_((options_.stateDir.empty() ? paths::stateDir() : options_.stateDir) + "/os-shell-prefs.json") {
    if (options_.binDir.empty()) options_.binDir = paths::localBin();
    if (options_.stateDir.empty()) options_.stateDir = paths::stateDir();
    if (options_.runtimeDir.empty()) options_.runtimeDir = paths::runtimeDir();
}

SystemControlService::~SystemControlService() {
    reactor_.cancel(sysState(this).batteryTimer);
    system_.close();
    reactor_.unwatch(brightnessWatch_);
    if (brightnessFd_ >= 0) close(brightnessFd_);
    dropSysState(this);
}

void SystemControlService::start() {
    bar_ = BarPrefs::load(options_.stateDir);
    prefs_.load();
    readTheme();
    files_.add(options_.stateDir, [this](const std::string& name) {
        if (name == "system-theme") {
            readTheme();
        } else if (name == "quickshell-bar-prefs.json") {
            assign(bar_, BarPrefs::load(options_.stateDir), prefsChanged);
        } else if (name == "os-shell-prefs.json" && prefs_.load()) {
            prefsChanged.emit();
        }
    });
    watchBrightness();
    readBattery();
    if (options_.systemBus) connectSystemBus();
    readNetwork();
    // Both create their socket when they (re)start
    files_.add(options_.runtimeDir, [this](const std::string& name) {
        if (name == "hanul-ime.sock" && options_.watchIme && !imeProcess_) {
            imeRetries_ = 0;
            retryIme();
        } else if (name == "pipewire-0" && options_.watchAudio && !audioProcess_) {
            audioRetries_ = 0;
            retryAudio();
        }
    });
    if (options_.watchIme) watchIme();
    if (options_.watchAudio) watchAudio();
    sysState(this).audioMask = kAudioBoth;
    readAudio();
}

void SystemControlService::refresh() {
    sysState(this).audioMask = kAudioBoth;
    readAudio();
    if (brightnessFd_ >= 0) readBrightness();
    else watchBrightness(); // there may be a screen with a backlight again
    readBattery();
    readNetwork();
    readTheme();
    readBluetooth();
    readPowerProfile();
}

void SystemControlService::action(std::vector<std::string> argv, std::function<void(const ProcessResult&)> done,
                                  int timeoutMs) {
    const std::string title = argv.empty() ? "" : fs::path(argv[0]).filename().string();
    processes_.run(argv, [this, title, done = std::move(done)](const ProcessResult& r) {
        if (!r.ok()) {
            const std::string_view reason = trim(r.err.empty() ? r.out : r.err);
            failed.emit(title + ": " + (r.timedOut ? "timed out" : reason.empty() ? "failed" : std::string(reason)));
        }
        if (done) done(r);
    }, plainLocale(timeoutMs));
}

// ---- Input method ----

void SystemControlService::watchIme() {
    const int64_t started = nowMs();
    imeProcess_ = processes_.stream({options_.binDir + "/hanul-ctl", "watch"},
        [this](std::string_view line) { imeLine(line); },
        [this, started](const ProcessResult&) {
            imeProcess_ = 0;
            if (nowMs() - started > kHealthyMs) imeRetries_ = 0;
            ImeState next = ime_;
            next.running = next.composing = false;
            assign(ime_, next, imeChanged);
            retryIme();
        });
}

void SystemControlService::imeLine(std::string_view line) {
    const auto json = Json::parse(line);
    if (!json) return;
    const std::string mode = (*json)["mode"].string();
    if (mode != "hangul" && mode != "en") return;
    assign(ime_, ImeState{true, mode, (*json)["active"].boolean(), (*json)["composing"].boolean()}, imeChanged);
}

// The socket appears a moment before anyone listens on it, so a few attempts follow. After those,
// only the next start of hanul-ime wakes this up again.
void SystemControlService::retryIme() {
    if (imeRetries_ >= 6) return;
    reactor_.cancel(imeTimer_);
    imeTimer_ = reactor_.after(100 << imeRetries_++, [this] {
        if (!imeProcess_ && fileExists(options_.runtimeDir + "/hanul-ime.sock")) watchIme();
    });
}

void SystemControlService::toggleIme() {
    action({options_.binDir + "/hanul-ctl", "toggle"}, {}, 3000); // the watch reports the new mode
}

void SystemControlService::setIme(const std::string& mode) {
    if (mode == "hangul" || mode == "en") action({options_.binDir + "/hanul-ctl", "set", mode}, {}, 3000);
}

// ---- Sound ----

void SystemControlService::watchAudio() {
    const int64_t started = nowMs();
    audioProcess_ = processes_.stream({"pactl", "subscribe"},
        [this](std::string_view line) {
            // "Event 'change' on sink #56". Streams and clients (every wpctl call is one) don't matter.
            uint8_t mask = 0;
            if (line.find(" on sink #") != line.npos) mask |= kAudioSink;
            else if (line.find(" on source #") != line.npos) mask |= kAudioSource;
            else if (line.find(" on server") != line.npos) mask |= kAudioBoth;
            else return;
            sysState(this).audioMask |= mask;
            readAudioSoon();
        },
        [this, started](const ProcessResult& result) {
            audioProcess_ = 0;
            if (nowMs() - started > kHealthyMs) audioRetries_ = 0;
            // PipeWire restarted. Without its socket only the next start wakes this up again.
            const bool server = fileExists(options_.runtimeDir + "/pulse/native") || !envOr("PULSE_SERVER", "").empty();
            if (result.started && server) retryAudio();
        }, plainLocale());
}

void SystemControlService::retryAudio() {
    if (audioRetries_ >= 6) return;
    reactor_.cancel(audioRetryTimer_);
    audioRetryTimer_ = reactor_.after(500 << audioRetries_++, [this] {
        if (audioProcess_) return;
        watchAudio();
        sysState(this).audioMask |= kAudioBoth;
        readAudioSoon();
    });
}

void SystemControlService::readAudioSoon() {
    if (audioTimer_) return;
    audioTimer_ = reactor_.after(25, [this] {
        audioTimer_ = 0;
        readAudio();
    });
}

void SystemControlService::readAudio() {
    if (audioReading_) {
        audioDirty_ = true;
        return;
    }
    auto& st = sysState(this);
    uint8_t mask = st.audioInitialized ? st.audioMask : kAudioBoth;
    if (mask == 0) mask = kAudioBoth;
    st.audioMask = 0;

    audioReading_ = true;
    audioDirty_ = false;

    const bool wantSink = (mask & kAudioSink) != 0;
    const bool wantSource = (mask & kAudioSource) != 0;
    struct Pending {
        AudioState next;
        int left;
    };
    const auto pending = std::make_shared<Pending>(Pending{audio_, int(wantSink) + int(wantSource)});
    const auto finish = [this, pending]() {
        if (--pending->left > 0) return;
        sysState(this).audioInitialized = true;
        audioReading_ = false;
        // While the user drags the slider, their value is newer than this one
        if (!audioBusy_) assign(audio_, pending->next, audioChanged);
        if (audioDirty_) readAudioSoon();
    };
    if (wantSink) {
        processes_.run({"wpctl", "get-volume", kSink}, [pending, finish](const ProcessResult& sink) {
            pending->next.available = parseVolume(sink, pending->next.volume, pending->next.muted);
            finish();
        }, plainLocale(5000));
    }
    if (wantSource) {
        processes_.run({"wpctl", "get-volume", kSource}, [pending, finish](const ProcessResult& source) {
            pending->next.microphoneAvailable = parseVolume(source, pending->next.microphoneVolume, pending->next.microphoneMuted);
            finish();
        }, plainLocale(5000));
    }
}

void SystemControlService::setVolume(double value) {
    if (std::isnan(value)) return;
    wantedVolume_ = std::clamp(value, 0.0, 1.0);
    if (audio_.muted) wantedMute_ = false;
    AudioState next = audio_;
    next.volume = *wantedVolume_;
    next.muted = false;
    assign(audio_, next, audioChanged);
    pumpAudio();
}

void SystemControlService::adjustVolume(double delta) {
    if (audio_.available) setVolume(audio_.volume + delta);
}

void SystemControlService::toggleMute() {
    AudioState next = audio_;
    next.muted = !next.muted;
    wantedMute_ = next.muted;
    assign(audio_, next, audioChanged);
    pumpAudio();
}

void SystemControlService::toggleMicrophoneMute() {
    AudioState next = audio_;
    next.microphoneMuted = !next.microphoneMuted;
    wantedMicrophoneMute_ = next.microphoneMuted;
    assign(audio_, next, audioChanged);
    pumpAudio();
}

void SystemControlService::pumpAudio() {
    if (audioBusy_) return;
    std::vector<std::string> argv{"wpctl"};
    uint8_t touched = 0;
    if (wantedMute_) {
        argv.insert(argv.end(), {"set-mute", kSink, *wantedMute_ ? "1" : "0"});
        wantedMute_.reset();
        touched = kAudioSink;
    } else if (wantedVolume_) {
        argv.insert(argv.end(), {"set-volume", kSink, number(*wantedVolume_)});
        wantedVolume_.reset();
        touched = kAudioSink;
    } else if (wantedMicrophoneMute_) {
        argv.insert(argv.end(), {"set-mute", kSource, *wantedMicrophoneMute_ ? "1" : "0"});
        wantedMicrophoneMute_.reset();
        touched = kAudioSource;
    } else {
        return;
    }
    sysState(this).audioWriteMask |= touched;
    audioBusy_ = true;
    action(argv, [this](const ProcessResult&) {
        audioBusy_ = false;
        pumpAudio();
        if (!audioBusy_) {
            auto& st = sysState(this);
            st.audioMask |= st.audioWriteMask;
            st.audioWriteMask = 0;
            readAudioSoon();
        }
    }, 5000);
}

// ---- Brightness ----

void SystemControlService::watchBrightness() {
    std::error_code ec;
    std::vector<std::string> devices;
    for (const auto& entry : fs::directory_iterator(options_.sysfs + "/backlight", ec)) devices.push_back(entry.path());
    std::sort(devices.begin(), devices.end());
    if (devices.empty()) return;
    backlight_ = devices.front();
    // Cache read-only max_brightness once to avoid repeated sysfs open/close churn
    if (const auto maxVal = readNumber(backlight_ + "/max_brightness"); maxVal && *maxVal > 0)
        sysState(this).maxBrightness = *maxVal;
    // The kernel flags this attribute with POLLPRI on every change, whoever makes it
    brightnessFd_ = open((backlight_ + "/actual_brightness").c_str(), O_RDONLY | O_CLOEXEC);
    if (brightnessFd_ >= 0) {
        brightnessWatch_ = reactor_.watch(brightnessFd_, EPOLLPRI, [this](uint32_t) { readBrightness(); });
    }
    readBrightness();
}

void SystemControlService::readBrightness() {
    std::optional<int64_t> now;
    if (brightnessFd_ >= 0) {
        // Reading both re-arms POLLPRI and returns the current actual_brightness with zero fd churn
        char buffer[32];
        const ssize_t n = pread(brightnessFd_, buffer, sizeof buffer, 0);
        if (n > 0) {
            now = parseInt64(std::string_view(buffer, size_t(n)));
        } else if (n == 0 || errno != EINTR) {
            // The device is gone, and its file would report that without end
            reactor_.unwatch(brightnessWatch_);
            brightnessWatch_ = 0;
            close(brightnessFd_);
            brightnessFd_ = -1;
        }
    }
    if (backlight_.empty() || brightnessBusy_) return;
    if (!now) now = readNumber(backlight_ + "/brightness");
    int64_t maxVal = sysState(this).maxBrightness;
    if (maxVal <= 0) {
        if (const auto m = readNumber(backlight_ + "/max_brightness"); m && *m > 0) {
            maxVal = *m;
            sysState(this).maxBrightness = maxVal;
        }
    }
    BrightnessState next;
    if (now && maxVal > 0) next = {true, std::clamp(double(*now) / double(maxVal), 0.0, 1.0)};
    assign(brightness_, next, brightnessChanged);
}

void SystemControlService::setBrightness(double value) {
    if (std::isnan(value)) return;
    const double clamped = std::clamp(value, 0.05, 1.0);
    brightnessStep_ = 0;
    wantedBrightness_ = int(std::lround(clamped * 100));
    assign(brightness_, BrightnessState{brightness_.available, clamped}, brightnessChanged);
    pumpBrightness();
}

void SystemControlService::adjustBrightness(int percentagePoints) {
    brightnessStep_ += percentagePoints;
    pumpBrightness();
}

// One brightnessctl at a time. Requests made while it runs are merged, so a slider doesn't start a
// process per pixel and key repeats aren't lost.
void SystemControlService::pumpBrightness() {
    if (brightnessBusy_) return;
    std::string argument;
    if (wantedBrightness_) {
        argument = std::to_string(*wantedBrightness_) + "%";
        wantedBrightness_.reset();
    } else if (brightnessStep_ != 0) {
        // Never all the way to a black screen
        const int now = int(std::lround(brightness_.value * 100));
        argument = std::to_string(std::clamp(now + brightnessStep_, std::min(now, 5), 100)) + "%";
        brightnessStep_ = 0;
    } else {
        return;
    }
    brightnessBusy_ = true;
    action({"brightnessctl", "-m", "-c", "backlight", "set", argument}, [this](const ProcessResult&) {
        brightnessBusy_ = false;
        if (!wantedBrightness_) readBrightness();
        pumpBrightness();
    }, 5000);
}

// ---- Battery ----

void SystemControlService::readBattery() {
    BatteryState next;
    const std::string root = options_.sysfs + "/power_supply";
    DIR* dirp = opendir(root.c_str());
    if (!dirp) {
        assign(battery_, next, batteryChanged);
        return;
    }
    std::vector<std::string> names;
    while (const dirent* ent = readdir(dirp)) {
        if (ent->d_name[0] == '.') continue;
        names.emplace_back(ent->d_name);
    }
    closedir(dirp);
    std::sort(names.begin(), names.end()); // BAT0 before anything in lower case

    const int rootFd = open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (rootFd < 0) {
        assign(battery_, next, batteryChanged);
        return;
    }
    char buf[64];
    for (const std::string& name : names) {
        const int fd = openat(rootFd, name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) continue;
        const std::string_view type = readSmallAt(fd, "type", buf, sizeof buf);
        if (type == "Mains" || type == "USB") {
            next.onAcPower = next.onAcPower || readNumberAt(fd, "online").value_or(0) == 1;
            close(fd);
            continue;
        }
        // Mice and headsets are batteries too
        if (type != "Battery" || next.available || readSmallAt(fd, "scope", buf, sizeof buf) == "Device") {
            close(fd);
            continue;
        }
        if (readNumberAt(fd, "present").value_or(1) == 0) {
            close(fd);
            continue;
        }
        next.available = true;
        next.percent = int(std::clamp<int64_t>(readNumberAt(fd, "capacity").value_or(0), 0, 100));
        const std::string_view status = readSmallAt(fd, "status", buf, sizeof buf);
        next.status = status == "Charging"  ? BatteryState::Status::Charging
            : status == "Discharging"  ? BatteryState::Status::Discharging
            : status == "Not charging" ? BatteryState::Status::NotCharging
            : status == "Full"         ? BatteryState::Status::Full
                                       : BatteryState::Status::Unknown;
        next.cycleCount = int(readNumberAt(fd, "cycle_count").value_or(0));
        const int64_t voltage = readNumberAt(fd, "voltage_now").value_or(0);
        const auto energy = [&](const char* energyAttr, const char* chargeAttr) {
            if (const auto uwh = readNumberAt(fd, energyAttr)) return double(*uwh) / 1e6;
            const double uah = double(readNumberAt(fd, chargeAttr).value_or(0));
            return uah * double(voltage) / 1e12;
        };
        next.energyWh = energy("energy_now", "charge_now");
        next.energyFullWh = energy("energy_full", "charge_full");
        next.energyDesignWh = energy("energy_full_design", "charge_full_design");
        if (const auto power = readNumberAt(fd, "power_now")) {
            const BatteryPower decoded = decodeBatteryPower(*power, voltage);
            next.watts = decoded.watts;
            next.wattsCorrected = decoded.corrected;
        } else if (const auto current = readNumberAt(fd, "current_now")) {
            const double watts = std::fabs(double(*current)) * double(voltage) / 1e12;
            if (watts <= kPlausibleWatts) next.watts = watts;
        }
        close(fd);
    }
    close(rootFd);
    assign(battery_, next, batteryChanged);
}

// ---- Network ----

void SystemControlService::readNetworkSoon(int delayMs) {
    reactor_.cancel(networkTimer_);
    networkTimer_ = reactor_.after(delayMs, [this] { readNetwork(); });
}

namespace {

// SSID last and unescaped, so colons inside it are safe
const std::vector<std::string> kWifiList{"nmcli", "-t", "-e", "no", "-f", "ACTIVE,SIGNAL,SECURITY,SSID",
                                         "dev", "wifi", "list", "--rescan"};

std::vector<WifiNetwork> parseWifi(const std::string& text) {
    std::vector<WifiNetwork> out;
    std::string_view sv(text);
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        const std::string_view line = sv.substr(0, nl);
        sv.remove_prefix(nl == sv.npos ? sv.size() : nl + 1);
        const size_t a = line.find(':');
        if (a == line.npos) continue;
        const size_t b = line.find(':', a + 1);
        if (b == line.npos) continue;
        const size_t c = line.find(':', b + 1);
        if (c == line.npos) continue;
        const std::string_view ssid = line.substr(c + 1);
        if (ssid.empty()) continue; // hidden
        WifiNetwork n;
        n.connected = line.substr(0, a) == "yes";
        std::from_chars(line.data() + a + 1, line.data() + b, n.signal);
        n.security = std::string(line.substr(b + 1, c - b - 1));
        n.ssid = std::string(ssid);
        // One entry per network, although every access point is listed
        const auto same = std::find_if(out.begin(), out.end(), [&n](const WifiNetwork& o) { return o.ssid == n.ssid; });
        if (same == out.end()) {
            out.push_back(std::move(n));
        } else if (n.connected || (!same->connected && n.signal > same->signal)) {
            *same = std::move(n);
        }
    }
    std::sort(out.begin(), out.end(), [](const WifiNetwork& x, const WifiNetwork& y) {
        return x.connected != y.connected ? x.connected : x.signal > y.signal;
    });
    return out;
}

} // namespace

void SystemControlService::readNetwork() {
    if (networkReading_) {
        networkDirty_ = true;
        return;
    }
    networkReading_ = true;
    networkDirty_ = false;

    const auto finish = [this](NetworkState next) {
        networkReading_ = false;
        assign(network_, std::move(next), networkChanged);
        if (networkDirty_) readNetworkSoon(100);
    };

    const auto readViaNmcli = [this, finish]() {
        processes_.run({"nmcli", "radio", "wifi"}, [this, finish](const ProcessResult& radio) {
            NetworkState next;
            next.available = radio.ok();
            next.wifiEnabled = trim(radio.out) == "enabled";
            if (!next.available || !next.wifiEnabled) {
                finish(std::move(next));
                return;
            }
            std::vector<std::string> list = kWifiList;
            list.push_back("no"); // the cache, without waking the radio
            processes_.run(list, [next, finish](const ProcessResult& r) mutable {
                if (r.ok() && next.wifiEnabled) {
                    for (const WifiNetwork& n : parseWifi(r.out)) {
                        if (!n.connected) continue;
                        next.ssid = n.ssid;
                        next.signal = n.signal;
                    }
                }
                finish(std::move(next));
            }, plainLocale());
        }, plainLocale());
    };

    // Fast path: query NetworkManager directly over the already-open system bus (zero nmcli forks)
    if (sysState(this).systemBusOpen && system_) {
        BusMessage msg = system_.methodCall(kNm, kNmPath, "org.freedesktop.DBus.Properties", "GetAll");
        if (msg) {
            sd_bus_message_set_auto_start(msg.get(), 0);
            sd_bus_message_append(msg.get(), "s", kNm);
            system_.call(std::move(msg), [this, finish, readViaNmcli](sd_bus_message* m, const sd_bus_error* error) {
                NetworkState next;
                std::vector<std::string> devices;
                if (error) {
                    // NetworkManager is not on this system bus (e.g. sandbox with mocked nmcli): fall back.
                    readViaNmcli();
                    return;
                }
                next.available = true;
                readProperties(m, [&](const std::string& key, sd_bus_message* v) {
                    if (key == "WirelessEnabled") {
                        next.wifiEnabled = variantBool(v);
                    } else if (key == "Devices") {
                        const char* contents = nullptr;
                        char type = 0;
                        if (sd_bus_message_peek_type(v, &type, &contents) > 0 && type == 'v' && contents
                            && std::string_view(contents) == "ao") {
                            sd_bus_message_enter_container(v, 'v', "ao");
                            sd_bus_message_enter_container(v, 'a', "o");
                            const char* devPath = nullptr;
                            while (sd_bus_message_read_basic(v, 'o', &devPath) > 0)
                                if (devPath && *devPath) devices.emplace_back(devPath);
                            sd_bus_message_exit_container(v);
                            sd_bus_message_exit_container(v);
                        } else {
                            sd_bus_message_skip(v, "v");
                        }
                    } else {
                        sd_bus_message_skip(v, "v");
                    }
                });
                if (!next.wifiEnabled || devices.empty()) {
                    finish(std::move(next));
                    return;
                }
                struct Pending {
                    NetworkState next;
                    int left;
                };
                const auto pending = std::make_shared<Pending>(Pending{std::move(next), int(devices.size())});
                const auto stepDone = [pending, finish]() {
                    if (--pending->left == 0) finish(std::move(pending->next));
                };
                for (const std::string& devPath : devices) {
                    system_.getAll(kNm, devPath, "org.freedesktop.NetworkManager.Device.Wireless",
                                   [this, pending, stepDone](sd_bus_message* reply, const sd_bus_error* err) {
                        std::string apPath;
                        if (!err) {
                            readProperties(reply, [&](const std::string& key, sd_bus_message* v) {
                                if (key == "ActiveAccessPoint") apPath = variantString(v);
                                else sd_bus_message_skip(v, "v");
                            });
                        }
                        if (!apPath.empty() && apPath != "/") {
                            pending->left++;
                            system_.getAll(kNm, apPath, "org.freedesktop.NetworkManager.AccessPoint",
                                           [pending, stepDone](sd_bus_message* apReply, const sd_bus_error* apErr) {
                                if (!apErr) {
                                    std::string ssid;
                                    int signal = 0;
                                    readProperties(apReply, [&](const std::string& key, sd_bus_message* v) {
                                        if (key == "Ssid") {
                                            const char* contents = nullptr;
                                            char type = 0;
                                            if (sd_bus_message_peek_type(v, &type, &contents) > 0 && type == 'v'
                                                && contents && std::string_view(contents) == "ay") {
                                                sd_bus_message_enter_container(v, 'v', "ay");
                                                const void* ptr = nullptr;
                                                size_t len = 0;
                                                if (sd_bus_message_read_array(v, 'y', &ptr, &len) >= 0 && ptr && len > 0)
                                                    ssid.assign(static_cast<const char*>(ptr), len);
                                                sd_bus_message_exit_container(v);
                                            } else {
                                                sd_bus_message_skip(v, "v");
                                            }
                                        } else if (key == "Strength") {
                                            signal = int(variantInteger(v, 0));
                                        } else {
                                            sd_bus_message_skip(v, "v");
                                        }
                                    });
                                    if (!ssid.empty()) {
                                        pending->next.ssid = std::move(ssid);
                                        pending->next.signal = signal;
                                    }
                                }
                                stepDone();
                            });
                        }
                        stepDone();
                    });
                }
            });
            return;
        }
    }

    // Fallback when systemBus is disabled (e.g. unit tests with scripted nmcli)
    readViaNmcli();
}

void SystemControlService::setWifiEnabled(bool enabled) {
    NetworkState next = network_;
    next.wifiEnabled = enabled;
    if (!enabled) next.ssid.clear();
    assign(network_, next, networkChanged);
    action({"nmcli", "radio", "wifi", enabled ? "on" : "off"}, [this](const ProcessResult&) { readNetworkSoon(300); });
}

void SystemControlService::listWifi(bool rescan, std::function<void(bool, std::vector<WifiNetwork>)> reply) {
    std::vector<std::string> argv = kWifiList;
    argv.push_back(rescan ? "yes" : "no");
    processes_.run(argv, [reply = std::move(reply)](const ProcessResult& r) {
        if (reply) reply(r.ok(), parseWifi(r.out));
    }, plainLocale(30000));
}

void SystemControlService::connectWifi(const std::string& ssid, std::function<void(bool, const std::string&)> reply) {
    processes_.run({"nmcli", "--wait", "25", "dev", "wifi", "connect", ssid},
                   [this, reply = std::move(reply)](const ProcessResult& r) {
        readNetworkSoon(100);
        if (reply) reply(r.ok(), std::string(trim(r.err.empty() ? r.out : r.err)));
    }, plainLocale(30000));
}

// ---- Bluetooth, power profile and other system bus sources ----

void SystemControlService::connectSystemBus() {
    if (!system_.openSystem()) return;
    sysState(this).systemBusOpen = true;
    system_.onLost([this] {
        sysState(this).systemBusOpen = false;
        assign(bluetooth_, BluetoothState{}, bluetoothChanged);
    }, [this] {
        connectSystemBus();
        if (!system_) return false;
        readBattery();
        readNetworkSoon(250);
        return true;
    });
    const auto readBatterySoon = [this] {
        auto& st = sysState(this);
        if (st.batteryTimer) return;
        st.batteryTimer = reactor_.after(60, [this] {
            sysState(this).batteryTimer = 0;
            readBattery();
        });
    };
    const std::string changedRule = "type='signal',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',";
    system_.match(changedRule + "sender='org.freedesktop.UPower',path='/org/freedesktop/UPower/devices/DisplayDevice'",
                  [readBatterySoon](sd_bus_message*) { readBatterySoon(); });
    system_.match(changedRule + "sender='org.freedesktop.UPower',path='/org/freedesktop/UPower'",
                  [readBatterySoon](sd_bus_message*) { readBatterySoon(); }); // plugged in or out
    // Only the manager object. Access points report every change in signal strength.
    system_.match(changedRule + "sender='org.freedesktop.NetworkManager',path='/org/freedesktop/NetworkManager'",
                  [this](sd_bus_message* m) {
        readString(m);
        bool relevant = false;
        readProperties(m, [&relevant](const std::string& key, sd_bus_message* v) {
            sd_bus_message_skip(v, "v");
            relevant = relevant || key == "WirelessEnabled" || key == "ActiveConnections" || key == "PrimaryConnection"
                || key == "State" || key == "Connectivity";
        });
        if (relevant) readNetworkSoon(250);
    });
    system_.match(changedRule + "sender='org.bluez',path_namespace='/org/bluez'", [this](sd_bus_message* m) {
        const std::string interface = readString(m);
        bool relevant = false;
        // Scanning reports RSSI many times a second
        readProperties(m, [&relevant](const std::string& key, sd_bus_message* v) {
            sd_bus_message_skip(v, "v");
            relevant = relevant || key == "Powered" || key == "Connected" || key == "Paired" || key == "Alias"
                || key == "Percentage";
        });
        if (relevant) readBluetoothSoon();
    });
    for (const char* member : {"InterfacesAdded", "InterfacesRemoved"})
        system_.match(std::string("type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager',member='")
                          + member + "'", [this](sd_bus_message*) { readBluetoothSoon(); });
    system_.match("type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',"
                  "arg0='org.bluez'", [this](sd_bus_message*) { readBluetoothSoon(); });
    system_.match(changedRule + "path='" + kProfilesPath + "'", [this](sd_bus_message*) { readPowerProfile(); });
    readBluetooth();
    readPowerProfile();
}

void SystemControlService::readBluetoothSoon() {
    if (bluetoothTimer_) return;
    bluetoothTimer_ = reactor_.after(60, [this] {
        bluetoothTimer_ = 0;
        readBluetooth();
    });
}

// BlueZ is asked directly: `bluetoothctl` waits forever when its daemon is not running
void SystemControlService::readBluetooth() {
    BusMessage m = system_.methodCall("org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects");
    if (!m) return;
    sd_bus_message_set_auto_start(m.get(), 0);
    system_.call(std::move(m), [this](sd_bus_message* reply, const sd_bus_error* error) {
        BluetoothState next;
        if (!error && sd_bus_message_enter_container(reply, 'a', "{oa{sa{sv}}}") > 0) {
            while (sd_bus_message_enter_container(reply, 'e', "oa{sa{sv}}") > 0) {
                readString(reply);
                BluetoothDevice device;
                bool isDevice = false;
                sd_bus_message_enter_container(reply, 'a', "{sa{sv}}");
                while (sd_bus_message_enter_container(reply, 'e', "sa{sv}") > 0) {
                    const std::string interface = readString(reply);
                    const bool isAdapter = interface == "org.bluez.Adapter1";
                    isDevice = isDevice || interface == "org.bluez.Device1";
                    next.available = next.available || isAdapter;
                    readProperties(reply, [&](const std::string& key, sd_bus_message* v) {
                        if (isAdapter && key == "Powered") next.powered = variantBool(v) || next.powered;
                        else if (interface == "org.bluez.Battery1" && key == "Percentage") device.battery = int(variantInteger(v, -1));
                        else if (interface != "org.bluez.Device1") sd_bus_message_skip(v, "v");
                        else if (key == "Address") device.address = variantString(v);
                        else if (key == "Alias") device.name = variantString(v);
                        else if (key == "Icon") device.icon = variantString(v);
                        else if (key == "Connected") device.connected = variantBool(v);
                        else if (key == "Paired") device.paired = variantBool(v);
                        else sd_bus_message_skip(v, "v");
                    });
                    sd_bus_message_exit_container(reply);
                }
                sd_bus_message_exit_container(reply);
                sd_bus_message_exit_container(reply);
                if (isDevice && (device.paired || device.connected)) next.devices.push_back(std::move(device));
            }
        }
        std::stable_sort(next.devices.begin(), next.devices.end(),
                         [](const auto& a, const auto& b) { return a.connected > b.connected; });
        assign(bluetooth_, next, bluetoothChanged);
    });
}

void SystemControlService::setBluetoothEnabled(bool enabled) {
    if (!bluetooth_.available) return;
    BluetoothState next = bluetooth_;
    next.powered = enabled;
    assign(bluetooth_, next, bluetoothChanged);
    action({"bluetoothctl", "power", enabled ? "on" : "off"}, [this](const ProcessResult&) { readBluetoothSoon(); }, 10000);
}

void SystemControlService::connectBluetooth(const std::string& address, bool connect, std::function<void(bool)> reply) {
    const bool valid = address.size() == 17
        && address.find_first_not_of("0123456789ABCDEFabcdef:") == address.npos;
    if (!valid) {
        if (reply) reactor_.post([reply] { reply(false); });
        return;
    }
    action({"bluetoothctl", connect ? "connect" : "disconnect", address}, [this, reply](const ProcessResult& r) {
        readBluetoothSoon();
        if (reply) reply(r.ok());
    }, 25000);
}

void SystemControlService::readPowerProfile() {
    system_.getAll(kProfiles, kProfilesPath, kProfiles, [this](sd_bus_message* m, const sd_bus_error* error) {
        PowerProfileState next;
        if (!error) {
            readProperties(m, [&next](const std::string& key, sd_bus_message* v) {
                const char* contents = nullptr;
                char type = 0;
                sd_bus_message_peek_type(v, &type, &contents);
                if (key == "ActiveProfile") {
                    next.active = variantString(v);
                } else if (key == "Profiles" && contents && std::string_view(contents) == "aa{sv}") {
                    sd_bus_message_enter_container(v, 'v', contents);
                    sd_bus_message_enter_container(v, 'a', "a{sv}");
                    while (sd_bus_message_at_end(v, 0) == 0) {
                        if (!readProperties(v, [&next](const std::string& field, sd_bus_message* f) {
                                if (field == "Profile") next.available.push_back(variantString(f));
                                else sd_bus_message_skip(f, "v");
                            }))
                            break;
                    }
                    sd_bus_message_exit_container(v);
                    sd_bus_message_exit_container(v);
                } else {
                    sd_bus_message_skip(v, "v");
                }
            });
        }
        assign(profile_, next, powerProfileChanged);
    });
}

void SystemControlService::setPowerProfile(const std::string& profile) {
    if (std::find(profile_.available.begin(), profile_.available.end(), profile) == profile_.available.end()) return;
    PowerProfileState next = profile_;
    next.active = profile;
    assign(profile_, next, powerProfileChanged);
    action({"powerprofilesctl", "set", profile}, [this](const ProcessResult& r) {
        if (!r.ok()) readPowerProfile();
    });
}

// ---- Theme and preferences ----

void SystemControlService::readTheme() {
    if (themeBusy_ || wantedTheme_) return; // about to change anyway
    char buf[32];
    const std::string_view mode = readSmallPath(options_.stateDir + "/system-theme", buf, sizeof buf);
    if (mode == "light" || mode == "dark") assign(lightMode_, mode == "light", themeChanged);
}

void SystemControlService::setLightMode(bool light) {
    wantedTheme_ = light;
    assign(lightMode_, light, themeChanged);
    pumpTheme();
}

// One switch at a time: two runs at once would leave a mix of both themes
void SystemControlService::pumpTheme() {
    if (themeBusy_ || !wantedTheme_) return;
    themeBusy_ = true;
    const std::string mode = *wantedTheme_ ? "light" : "dark";
    wantedTheme_.reset();
    action({options_.binDir + "/system-theme", mode}, [this](const ProcessResult&) {
        themeBusy_ = false;
        pumpTheme();
        readTheme();
    }, 60000);
}

void SystemControlService::setBarPrefs(const BarPrefs& prefs) {
    if (!prefs.save(options_.stateDir)) {
        failed.emit("bar preferences: cannot be saved");
        return;
    }
    assign(bar_, prefs, prefsChanged);
}

void SystemControlService::setPref(std::string_view key, Json value) {
    if (!prefs_.set(key, std::move(value))) failed.emit("preferences: cannot be saved");
    prefsChanged.emit();
}

// ---- Session ----

void SystemControlService::lockScreen() {
    // os-lock ends with 0 when the session was unlocked, or another os-lock has it. Hyprlock takes over when
    // os-lock is missing or cannot lock.
    processes_.detach({"sh", "-c", "\"$0\" || pidof hyprlock || exec hyprlock", options_.binDir + "/os-lock"});
}
void SystemControlService::suspend() { action({"systemctl", "suspend"}); }
void SystemControlService::logOut() {
    processes_.detach({"sh", "-c", "uwsm check is-active && uwsm stop || hyprctl dispatch 'hl.dsp.exit()'"});
}
void SystemControlService::reboot() { action({"systemctl", "reboot"}); }
void SystemControlService::powerOff() { action({"systemctl", "poweroff"}); }

} // namespace os_services
