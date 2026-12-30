#include "os_services/system_control_service.hpp"

#include "os_services/paths.hpp"

#include <fcntl.h>
#include <sys/epoll.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <map>
#include <set>

namespace os_services {
namespace {

namespace fs = std::filesystem;

constexpr double kPlausibleWatts = 150; // more than any charger or load of these machines
constexpr const char* kSink = "@DEFAULT_AUDIO_SINK@";
constexpr const char* kSource = "@DEFAULT_AUDIO_SOURCE@";
constexpr const char* kProfiles = "org.freedesktop.UPower.PowerProfiles";
constexpr const char* kProfilesPath = "/org/freedesktop/UPower/PowerProfiles";

// A watcher that lived this long did not fail to start, so it may be restarted from scratch
constexpr int64_t kHealthyMs = 5000;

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

std::optional<int64_t> readNumber(const std::string& path) {
    const auto text = readFile(path);
    if (!text) return {};
    const std::string_view t = trim(*text);
    int64_t value;
    if (const auto r = std::from_chars(t.data(), t.data() + t.size(), value); r.ec == std::errc{}) return value;
    // An unsigned 64-bit value that wrapped below zero
    uint64_t wide;
    if (const auto r = std::from_chars(t.data(), t.data() + t.size(), wide); r.ec == std::errc{}) return int64_t(wide);
    return {};
}

std::string readWord(const std::string& path) {
    const auto text = readFile(path);
    return text ? std::string(trim(*text)) : "";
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
    system_.close();
    reactor_.unwatch(brightnessWatch_);
    if (brightnessFd_ >= 0) close(brightnessFd_);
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
    readNetwork();
    if (options_.systemBus) connectSystemBus();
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
    readAudio();
}

void SystemControlService::refresh() {
    readAudio();
    readBrightness();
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
            if (line.find(" on sink #") == line.npos && line.find(" on source #") == line.npos
                && line.find(" on server") == line.npos)
                return;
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
    audioReading_ = true;
    audioDirty_ = false;
    processes_.run({"wpctl", "get-volume", kSink}, [this](const ProcessResult& sink) {
        AudioState next = audio_;
        next.available = parseVolume(sink, next.volume, next.muted);
        processes_.run({"wpctl", "get-volume", kSource}, [this, next](const ProcessResult& source) mutable {
            next.microphoneAvailable = parseVolume(source, next.microphoneVolume, next.microphoneMuted);
            audioReading_ = false;
            // While the user drags the slider, their value is newer than this one
            if (!audioBusy_) assign(audio_, next, audioChanged);
            if (audioDirty_) readAudioSoon();
        }, plainLocale(5000));
    }, plainLocale(5000));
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
    if (wantedMute_) {
        argv.insert(argv.end(), {"set-mute", kSink, *wantedMute_ ? "1" : "0"});
        wantedMute_.reset();
    } else if (wantedVolume_) {
        argv.insert(argv.end(), {"set-volume", kSink, number(*wantedVolume_)});
        wantedVolume_.reset();
    } else if (wantedMicrophoneMute_) {
        argv.insert(argv.end(), {"set-mute", kSource, *wantedMicrophoneMute_ ? "1" : "0"});
        wantedMicrophoneMute_.reset();
    } else {
        return;
    }
    audioBusy_ = true;
    action(argv, [this](const ProcessResult&) {
        audioBusy_ = false;
        pumpAudio();
        if (!audioBusy_) readAudioSoon();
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
    // The kernel flags this attribute with POLLPRI on every change, whoever makes it
    brightnessFd_ = open((backlight_ + "/actual_brightness").c_str(), O_RDONLY | O_CLOEXEC);
    if (brightnessFd_ >= 0) {
        brightnessWatch_ = reactor_.watch(brightnessFd_, EPOLLPRI, [this](uint32_t) { readBrightness(); });
    }
    readBrightness();
}

void SystemControlService::readBrightness() {
    if (brightnessFd_ >= 0) {
        // Reading is what re-arms the notification
        char buffer[32];
        [[maybe_unused]] const ssize_t n = pread(brightnessFd_, buffer, sizeof buffer, 0);
    }
    if (backlight_.empty() || brightnessBusy_) return;
    const auto now = readNumber(backlight_ + "/brightness"), max = readNumber(backlight_ + "/max_brightness");
    BrightnessState next;
    if (now && max && *max > 0) next = {true, std::clamp(double(*now) / double(*max), 0.0, 1.0)};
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
    std::error_code ec;
    std::vector<std::string> supplies;
    for (const auto& entry : fs::directory_iterator(options_.sysfs + "/power_supply", ec)) supplies.push_back(entry.path());
    std::sort(supplies.begin(), supplies.end()); // BAT0 before anything in lower case
    for (const std::string& dir : supplies) {
        const std::string type = readWord(dir + "/type");
        if (type == "Mains" || type == "USB") {
            next.onAcPower = next.onAcPower || readNumber(dir + "/online").value_or(0) == 1;
            continue;
        }
        // Mice and headsets are batteries too
        if (type != "Battery" || next.available || readWord(dir + "/scope") == "Device") continue;
        if (readNumber(dir + "/present").value_or(1) == 0) continue;
        next.available = true;
        next.percent = int(std::clamp<int64_t>(readNumber(dir + "/capacity").value_or(0), 0, 100));
        const std::string status = readWord(dir + "/status");
        next.status = status == "Charging"  ? BatteryState::Status::Charging
            : status == "Discharging"  ? BatteryState::Status::Discharging
            : status == "Not charging" ? BatteryState::Status::NotCharging
            : status == "Full"         ? BatteryState::Status::Full
                                       : BatteryState::Status::Unknown;
        next.cycleCount = int(readNumber(dir + "/cycle_count").value_or(0));
        const int64_t voltage = readNumber(dir + "/voltage_now").value_or(0);
        const auto energy = [&](const char* suffix) {
            if (const auto uwh = readNumber(dir + "/energy_" + suffix)) return double(*uwh) / 1e6;
            const double uah = double(readNumber(dir + "/charge_" + suffix).value_or(0));
            return uah * double(voltage) / 1e12;
        };
        next.energyWh = energy("now");
        next.energyFullWh = energy("full");
        next.energyDesignWh = energy("full_design");
        if (const auto power = readNumber(dir + "/power_now")) {
            const BatteryPower decoded = decodeBatteryPower(*power, voltage);
            next.watts = decoded.watts;
            next.wattsCorrected = decoded.corrected;
        } else if (const auto current = readNumber(dir + "/current_now")) {
            const double watts = std::fabs(double(*current)) * double(voltage) / 1e12;
            if (watts <= kPlausibleWatts) next.watts = watts;
        }
    }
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
    for (const std::string& line : split(text, '\n')) {
        const size_t a = line.find(':'), b = line.find(':', a + 1), c = line.find(':', b + 1);
        if (a == line.npos || b == line.npos || c == line.npos) continue;
        WifiNetwork n;
        n.connected = line.substr(0, a) == "yes";
        std::from_chars(line.data() + a + 1, line.data() + b, n.signal);
        n.security = line.substr(b + 1, c - b - 1);
        n.ssid = line.substr(c + 1);
        if (n.ssid.empty()) continue; // hidden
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
    processes_.run({"nmcli", "radio", "wifi"}, [this](const ProcessResult& radio) {
        NetworkState next;
        next.available = radio.ok();
        next.wifiEnabled = trim(radio.out) == "enabled";
        std::vector<std::string> list = kWifiList;
        list.push_back("no"); // the cache, without waking the radio
        processes_.run(list, [this, next](const ProcessResult& r) mutable {
            if (r.ok() && next.wifiEnabled) {
                for (const WifiNetwork& n : parseWifi(r.out)) {
                    if (!n.connected) continue;
                    next.ssid = n.ssid;
                    next.signal = n.signal;
                }
            }
            networkReading_ = false;
            assign(network_, next, networkChanged);
            if (networkDirty_) readNetworkSoon(100);
        }, plainLocale());
    }, plainLocale());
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
    const std::string changedRule = "type='signal',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',";
    system_.match(changedRule + "sender='org.freedesktop.UPower',path='/org/freedesktop/UPower/devices/DisplayDevice'",
                  [this](sd_bus_message*) { readBattery(); });
    system_.match(changedRule + "sender='org.freedesktop.UPower',path='/org/freedesktop/UPower'",
                  [this](sd_bus_message*) { readBattery(); }); // plugged in or out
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
    const std::string mode = readWord(options_.stateDir + "/system-theme");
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
