// Hardware and system state: input method, sound, brightness, battery, Wi-Fi, Bluetooth, power
// profile, theme and preferences.
//
// Values are read when their source reports a change, never on a timer:
//   IME          `hanul-ctl watch` (pipe)           sound      `pactl subscribe` (pipe), then wpctl
//   brightness   sysfs notification                 battery    UPower signal, then sysfs
//   Wi-Fi        NetworkManager signal, then nmcli  Bluetooth  BlueZ signals
//   profile      power-profiles-daemon signal       theme, preferences   inotify
#pragma once

#include "os_services/bus.hpp"
#include "os_services/prefs.hpp"
#include "os_services/process.hpp"
#include "os_services/reactor.hpp"
#include "os_services/service.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace os_services {

struct ImeState {
    bool running = false;
    std::string mode = "en"; // "hangul" or "en"
    bool active = false, composing = false;
    bool operator==(const ImeState&) const = default;
};

struct AudioState {
    bool available = false;
    double volume = 0; // 1.0 is 100%; can be higher when another program boosts it
    bool muted = false;
    bool microphoneAvailable = false;
    double microphoneVolume = 0;
    bool microphoneMuted = false;
    bool operator==(const AudioState&) const = default;
};

struct BrightnessState {
    bool available = false;
    double value = 0; // 0–1
    bool operator==(const BrightnessState&) const = default;
};

struct BatteryState {
    enum class Status { Unknown, Charging, Discharging, NotCharging, Full };
    bool available = false;
    int percent = 0;
    Status status = Status::Unknown;
    bool onAcPower = false;
    std::optional<double> watts; // magnitude; nothing when the firmware reports nonsense
    bool wattsCorrected = false; // recovered from a sign-wrapped reading, see decodeBatteryPower()
    double energyWh = 0, energyFullWh = 0, energyDesignWh = 0;
    int cycleCount = 0;

    bool charging() const { return status == Status::Charging || status == Status::Full; }
    // To empty or to full. Nothing while the rate is unknown or close to zero.
    std::optional<int> minutesLeft() const;
    bool operator==(const BatteryState&) const = default;
};

struct NetworkState {
    bool available = false, wifiEnabled = false;
    std::string ssid; // "" when not connected
    int signal = 0;   // 0–100 at the last refresh
    bool operator==(const NetworkState&) const = default;
};

struct WifiNetwork {
    std::string ssid, security;
    int signal = 0;
    bool connected = false;
};

struct BluetoothDevice {
    std::string address, name, icon;
    bool connected = false, paired = false;
    int battery = -1; // percent, when the device reports it
    bool operator==(const BluetoothDevice&) const = default;
};

struct BluetoothState {
    bool available = false, powered = false;
    std::vector<BluetoothDevice> devices; // paired or connected
    std::string connectedName() const;    // the first one, or ""
    bool operator==(const BluetoothState&) const = default;
};

struct PowerProfileState {
    std::string active; // "power-saver", "balanced" or "performance"; "" when unavailable
    std::vector<std::string> available;
    bool operator==(const PowerProfileState&) const = default;
};

struct BatteryPower {
    std::optional<double> watts;
    bool corrected = false;
};
// The HP OmniBook 5 (OB03XL pack) sometimes reports its current as a negative 16-bit milliamp value,
// which arrives as hundreds of watts. Readings above what a laptop can draw are decoded back with the
// voltage, and dropped when that makes no sense either.
BatteryPower decodeBatteryPower(int64_t powerNowUw, int64_t voltageNowUv);

class SystemControlService final : public Service {
public:
    struct Options {
        std::string sysfs = "/sys/class";
        std::string binDir;   // hanul-ctl and system-theme; default ~/.local/bin
        std::string stateDir; // default ~/.local/state
        std::string runtimeDir;
        bool systemBus = true;
        bool watchIme = true, watchAudio = true;
    };

    SystemControlService();
    explicit SystemControlService(Options options);
    ~SystemControlService() override;

    const char* name() const override { return "system-control"; }
    int fd() const override { return reactor_.fd(); }
    void dispatch() override { reactor_.dispatch(); }

    void start();
    // Re-reads everything once, e.g. when the control center opens
    void refresh();

    Signal<> imeChanged, audioChanged, brightnessChanged, batteryChanged, networkChanged, bluetoothChanged,
        powerProfileChanged, themeChanged, prefsChanged;
    Signal<const std::string&> failed; // an action failed: "command: reason"

    const ImeState& ime() const { return ime_; }
    const AudioState& audio() const { return audio_; }
    const BrightnessState& brightness() const { return brightness_; }
    const BatteryState& battery() const { return battery_; }
    const NetworkState& network() const { return network_; }
    const BluetoothState& bluetooth() const { return bluetooth_; }
    const PowerProfileState& powerProfile() const { return profile_; }
    bool lightMode() const { return lightMode_; }
    const BarPrefs& barPrefs() const { return bar_; }
    const ShellPrefs& prefs() const { return prefs_; }

    // Input method. Only ever talks to hanul-ime.
    void toggleIme();
    void setIme(const std::string& mode); // "hangul" or "en"

    // Sound. While a command runs, newer values replace waiting ones, so sliders can call these freely.
    void setVolume(double value); // 0–1, unmutes
    void adjustVolume(double delta);
    void toggleMute();
    void toggleMicrophoneMute();

    void setBrightness(double value);          // 0.05–1
    void adjustBrightness(int percentagePoints);

    void setWifiEnabled(bool enabled);
    void listWifi(bool rescan, std::function<void(bool ok, std::vector<WifiNetwork>)> reply);
    // A saved or open network. `message` holds nmcli's explanation when it fails.
    void connectWifi(const std::string& ssid, std::function<void(bool ok, const std::string& message)> reply);

    void setBluetoothEnabled(bool enabled);
    void connectBluetooth(const std::string& address, bool connect, std::function<void(bool ok)> reply = {});

    void setPowerProfile(const std::string& profile);

    void setLightMode(bool light);
    void toggleTheme() { setLightMode(!lightMode_); }

    void setBarPrefs(const BarPrefs& prefs);
    void setPref(std::string_view key, Json value);

    // Session
    void lockScreen();
    void suspend();
    void logOut();
    void reboot();
    void powerOff();

private:
    template <typename T>
    void assign(T& current, T next, const Signal<>& signal) {
        if (current == next) return;
        current = std::move(next);
        signal.emit();
    }
    void watchIme();
    void imeLine(std::string_view line);
    void retryIme();
    void retryAudio();
    void watchAudio();
    void readAudioSoon();
    void readAudio();
    void pumpAudio();
    void watchBrightness();
    void readBrightness();
    void pumpBrightness();
    void readBattery();
    void readNetworkSoon(int delayMs);
    void readNetwork();
    void readBluetoothSoon();
    void readBluetooth();
    void readPowerProfile();
    void connectSystemBus();
    void readTheme();
    void pumpTheme();
    void action(std::vector<std::string> argv, std::function<void(const ProcessResult&)> done = {}, int timeoutMs = 15000);

    Options options_;
    Reactor reactor_;
    ProcessRunner processes_{reactor_};
    DirWatcher files_{reactor_};
    Bus system_{reactor_};

    ImeState ime_;
    AudioState audio_;
    BrightnessState brightness_;
    BatteryState battery_;
    NetworkState network_;
    BluetoothState bluetooth_;
    PowerProfileState profile_;
    bool lightMode_ = true;
    BarPrefs bar_;
    ShellPrefs prefs_;

    ProcessRunner::Id imeProcess_ = 0, audioProcess_ = 0;
    int imeRetries_ = 0, audioRetries_ = 0;
    Reactor::Id imeTimer_ = 0, audioRetryTimer_ = 0, audioTimer_ = 0, networkTimer_ = 0, bluetoothTimer_ = 0;
    bool audioReading_ = false, audioDirty_ = false, networkReading_ = false, networkDirty_ = false;

    bool audioBusy_ = false;
    std::optional<double> wantedVolume_;
    std::optional<bool> wantedMute_, wantedMicrophoneMute_;

    int brightnessFd_ = -1;
    Reactor::Id brightnessWatch_ = 0;
    std::string backlight_; // its sysfs directory
    bool brightnessBusy_ = false;
    std::optional<int> wantedBrightness_;
    int brightnessStep_ = 0;

    bool themeBusy_ = false;
    std::optional<bool> wantedTheme_;
};

} // namespace os_services
