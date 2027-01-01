// Everything the pages show and do: the desktop's services, and the few things they do not cover
// (hanul-ime's unit, inputs.lua, two Hyprland options, facts about the machine).
//
// `changed` follows every change, once per pass of the event loop however much happened.
#pragma once

#include "BluetoothSound.h"
#include "GlassTint.h"
#include "InputsConfig.h"
#include "LineProcess.h"
#include "LumenIdScan.h"
#include "Options.h"
#include "UiUiLinux/EventLoop.h"
#include "UiUiLinux/WaylandApp.h"
#include "os_services/agent_service.hpp"
#include "os_services/hyprland_service.hpp"
#include "os_services/process.hpp"
#include "os_services/reactor.hpp"
#include "os_services/system_control_service.hpp"
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class Model {
    public:
    explicit Model(uiui::wayland::EventLoop &loop);
    ~Model();

    // Reads only what the first frame of `section` needs synchronously (no subprocesses, sockets or D-Bus).
    void prepareInitial(Section section, std::optional<bool> forcedDark,
                        const std::vector<uiui::wayland::OutputInfo> &outputs);
    // Starts live background services asynchronously after the first frame is presented.
    void startDeferred();
    std::function<void()> changed;

    // Loads what only this section needs, and forgets the messages of the last one
    void enter(Section section, bool initial = false);

    os_services::SystemControlService system;
    os_services::HyprlandService hyprland;
    os_services::AgentService agent;

    // ---- Appearance ----
    bool dark() const { return dark_; }
    void forceAppearance(bool dark) { dark_ = dark; } // until the desktop's theme changes
    const os_services::BarPrefs &barPrefs() const { return servicesStarted_ ? system.barPrefs() : initialBarPrefs_; }
    const os_services::BrightnessState &brightness() const { return servicesStarted_ ? system.brightness() : initialBrightness_; }
    const os_services::BatteryState &battery() const { return servicesStarted_ ? system.battery() : initialBattery_; }
    void setDark(bool dark);
    void setBrightness(double value);
    double glassTint() const { return glassTint_; }
    void setGlassTint(double value);
    void setBarEdge(const std::string &edge);
    void setBarAutoHide(bool on);
    void setWindowControlsCorner(const std::string &corner);
    std::string displaySummary() const;
    std::string fontName; // the desktop's font

    // ---- Network ----
    struct Wifi {
        std::string ssid;
        int signal = 0;
        bool secured = false, saved = false, connected = false;
        bool operator==(const Wifi &) const = default;
    };
    std::vector<Wifi> networks;
    bool scanning = false;     // the list is on its way
    bool rescanning = false;   // and the radio looks around for it
    bool networksKnown = false;
    std::string wifiTarget;    // being connected
    std::string wifiStatus;
    void scanWifi(bool rescan);
    void connectWifi(const Wifi &network);
    std::set<std::string> bluetoothBusy; // addresses
    std::string bluetoothStatus;
    void toggleBluetoothDevice(const os_services::BluetoothDevice &device);
    std::vector<BluetoothSound> bluetoothSound; // of the devices that are connected
    const BluetoothSound *soundOf(const std::string &address) const;
    std::string codecTarget; // the profile being switched to
    void setBluetoothCodec(const BluetoothSound &sound, const BluetoothCodec &codec);

    // ---- Sound ----
    const os_services::AudioState &audio() const { return audio_; }
    // What changes it
    os_services::SystemControlService &sound() { return audioListener_ ? audioListener_->service : system; }

    // ---- Input ----
    const os_services::ImeState &ime() const { return ime_; }
    bool imeKnown = false, imeActive = false, imeEnabled = false, imeRestarting = false;
    std::string imeStatus;
    void setImeEnabled(bool enabled);
    void restartIme();
    std::optional<InputsConfig> inputs; // nothing when there is no inputs.lua
    std::string inputsStatus;
    void setInput(InputKey key, const std::string &value);

    // ---- Windows ----
    std::optional<bool> snap, resizeOnBorder;
    std::string windowsStatus;
    // As Hyprland has it. It tells every window that it is maximized, so that none draws a frame.
    bool windowMaximized() const;
    // Out of sight, where the taskbar finds it. False when the window is not known yet
    bool minimizeWindow();
    void setLayout(const std::string &layout);
    void setSnap(bool on);
    void setResizeOnBorder(bool on);

    // ---- Agent ----
    struct AuditEntry {
        std::string time, action, detail;
        std::optional<bool> ok;
        bool operator==(const AuditEntry &) const = default;
    };
    std::vector<AuditEntry> audit; // newest first
    bool auditLoading = false;
    std::string auditStatus;
    void loadAudit();
    int bridgeTools = -1;           // of os-bridge-mcp; -1 until it answered
    std::string accessibility;      // "" until asked
    bool accessibilityWorks = false;

    // ---- Lumen ID ----
    struct LumenIdState {
        bool known = false;
        bool daemonOnline = false;
        bool enabled = false;
        bool autoDismiss = true;
        bool cameraAvailable = false;
        bool modelsReady = false;
        std::string cameraName;
        std::vector<LumenIdProfile> profiles;
        bool operator==(const LumenIdState &) const = default;
        bool ready() const { return daemonOnline && cameraAvailable && modelsReady; }
    };
    LumenIdState lumenId;
    bool lumenIdBusy = false;
    std::string lumenIdStatus;
    void readLumenId();
    void setLumenIdEnabled(bool enabled);
    void setLumenIdAutoDismiss(bool autoDismiss);
    void deleteLumenId(const std::string &id); // one face; does nothing without an id
    void deleteEveryLumenId();
    // The sheet over the window. It changes with every picture of the camera, too often for `changed`.
    LumenIdScan scan;
    std::function<void()> scanChanged;
    void startScan(LumenIdScan::Kind kind, std::string labelOverride = {});
    // Closes the sheet, and the camera with it when it is on
    void closeScan();

    // ---- System ----
    std::vector<std::pair<std::string, std::string>> machine; // label, value

    void copy(const std::string &text); // to the clipboard
    std::string copyStatus;

    // The last thing that a service could not do
    std::string failure;

    void refreshSoon();
    // Runs `task` once, later
    os_services::Reactor::Id after(int milliseconds, std::function<void()> task) {
        return local_.after(milliseconds, std::move(task));
    }
    void cancel(os_services::Reactor::Id id) {
        if (id) local_.cancel(id);
    }

    private:
    // hanul-ctl and pactl each run for as long as somebody listens. Only the sections that show what they say do,
    // so the two have a service of their own each, which goes again with the section.
    struct Listener {
        enum class To { Ime, Audio };
        Listener(uiui::wayland::EventLoop &loop, To what);
        os_services::SystemControlService service;
        std::unique_ptr<uiui::wayland::EventLoop::Watch> watch;
    };
    bool needsIme() const { return section_ == Section::Keyboard || imeRestarting || !imeModeToRestore_.empty(); }
    bool needsAudio() const { return section_ == Section::Sound; }
    void listen();
    void failed(const std::string &what);
    void imeReported(const os_services::ImeState &next);
    void ensureAgentStarted();
    void ensureInputsWatched();
    void enterAsync(Section section);
    void followBluetoothSound(bool follow);
    void readBluetoothSound();
    void codecSettled(const std::string &message);
    void readInitialBrightness();
    void readInitialBattery();
    void readTheme();
    void readInputs();
    void readImeUnit();
    void readWindowOptions();
    void readMachine(bool queryCompositor = true);
    void askBridge();
    void hangUpScan();
    void deleteFaces(std::vector<std::string> which, std::string done);
    void tellScan();
    void setWindowOption(const char *pref, std::optional<bool> &value, bool on);
    void saveInput(InputKey key, const std::string &value);
    // A reload of Hyprland's configuration undoes what is set live. `then` causes the reload.
    void keepLayoutOverReload(std::function<void()> then);
    void configReloaded();
    std::string windowOptionsLua(const std::string &layout) const;
    void applyLua(const std::string &lua);

    uiui::wayland::EventLoop &loop_;
    os_services::Reactor local_;
    os_services::ProcessRunner processes_{local_};
    os_services::DirWatcher files_{local_};
    GlassTintSender glassSender_;
    std::unique_ptr<LineProcess> scanProcess_;
    std::vector<std::unique_ptr<LineProcess>> hungUp_; // on their way out
    std::vector<std::unique_ptr<uiui::wayland::EventLoop::Watch>> watches_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

    Section section_ = Section::Display;
    bool servicesStarted_ = false, agentStarted_ = false, inputsWatched_ = false;
    bool refreshPending_ = false, entering_ = false, dark_ = false, forcedDark_ = false;
    os_services::BarPrefs initialBarPrefs_;
    os_services::BarPrefs lastBarPrefs_;
    os_services::BrightnessState initialBrightness_;
    double glassTint_ = kDefaultGlassTint;
    os_services::BatteryState initialBattery_;
    os_services::ImeState ime_;     // as last heard of
    os_services::AudioState audio_;
    std::unique_ptr<Listener> imeListener_, audioListener_;
    os_services::Reactor::Id lingerTimer_ = 0, imeFirstTimer_ = 0, audioFirstTimer_ = 0;
    os_services::Reactor::Id codecSwitchTimer_ = 0, imeReturnTimer_ = 0;
    std::string initialDisplaySummary_;
    std::string lastDisplaySummary_;
    std::string lastLayout_;
    bool wasMaximized_ = false;
    std::optional<bool> wifiWasOn_;
    bool scanAgain_ = false;
    // While the Bluetooth section is open
    os_services::ProcessRunner::Id cardEvents_ = 0;
    bool readingSound_ = false, readSoundAgain_ = false;
    std::string codecCard_, codecName_;
    size_t codecSwitch_ = 0;
    bool agentWasOnline_ = false, imeBusy_ = false;
    bool fontQueried_ = false, readingImeUnit_ = false, readImeUnitAgain_ = false;
    bool readingWindowOptions_ = false, readingLumenId_ = false, readLumenIdAgain_ = false;
    bool askingBridge_ = false, askingA11y_ = false;
    std::string imeModeToRestore_;
    size_t imeRestart_ = 0;
    std::set<std::string> chosenOptions_; // "snap", "resize": changed here, so kept over a reload
    std::string layoutToKeep_;
    std::chrono::steady_clock::time_point keepLayoutUntil_{};
};
