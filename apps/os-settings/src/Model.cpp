#include "Model.h"
#include "WindowButtons.h"
#include "os_services/paths.hpp"
#include <dirent.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/utsname.h>
#include <unistd.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>

using namespace os_services;

namespace {
constexpr const char *kImeUnit = "hanul-ime.service";
// The radio lists nothing for a moment after it is switched on
constexpr int kWifiWarmUpMs = 3000;
constexpr auto kKeepLayout = std::chrono::seconds(6);
constexpr int kAuditLines = 15;
// A headset sets its stream up again for another codec
constexpr int kCodecSwitchMs = 8000;
// Between two changes of the glass while its slider is dragged: ~25 Hz live cadence
constexpr int kGlassPauseMs = 40;
// A listener outlives its section by this: what was just set is still on its way, and sections are often flicked through
constexpr int kListenerLingerMs = 2000;
// By then a listener has said how things are. One that has nothing to say does not speak up
constexpr int kFirstReportMs = 600;
// A restarted input method that has not come back by then keeps the mode it starts with
constexpr int kImeReturnMs = 10000;

ProcessOptions plainLocale(int timeoutMs = 15000) {
    ProcessOptions options;
    options.env = {"LC_ALL=C.UTF-8", "LANGUAGE="};
    options.timeoutMs = timeoutMs;
    return options;
}

std::string reasonOf(const ProcessResult &result) {
    if (!result.started) return "명령을 찾을 수 없어요";
    if (result.timedOut) return "응답이 없어요";
    const auto text = trim(result.err.empty() ? result.out : result.err);
    return text.empty() ? "알 수 없는 오류" : std::string(text);
}

std::string lineOf(std::string_view text, std::string_view key) {
    for (const auto &line : split(text, '\n')) {
        if (line.starts_with(key)) return std::string(trim(std::string_view(line).substr(key.size())));
    }
    return {};
}

// {"a": 1, "b": "x"} -> a=1 b=x
std::string argumentsOf(const Json &args) {
    std::string out;
    for (const auto &[key, value] : args.members()) {
        out += (out.empty() ? "" : " ") + key + "=" + (value.isString() ? value.string() : value.dump());
    }
    std::replace(out.begin(), out.end(), '\n', ' ');
    return out;
}

std::string gib(double bytes, int decimals) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, bytes / double(1 << 30));
    return buffer;
}

std::string_view readSmallPath(const std::string &path, char *buf, size_t cap) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    const ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n <= 0) return {};
    return trim(std::string_view(buf, size_t(n)));
}

std::optional<int64_t> parseSysInt(std::string_view t) {
    if (t.empty()) return {};
    int64_t value = 0;
    if (std::from_chars(t.data(), t.data() + t.size(), value).ec == std::errc{}) return value;
    uint64_t wide = 0;
    if (std::from_chars(t.data(), t.data() + t.size(), wide).ec == std::errc{}) return int64_t(wide);
    return {};
}

std::optional<int64_t> readSysNumberAt(int dirFd, const char *name) {
    char buf[64];
    const int fd = openat(dirFd, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    const ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return {};
    return parseSysInt(trim(std::string_view(buf, size_t(n))));
}

std::string_view readSysWordAt(int dirFd, const char *name, char *buf, size_t cap) {
    const int fd = openat(dirFd, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return {};
    const ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n <= 0) return {};
    return trim(std::string_view(buf, size_t(n)));
}

std::string readSysWord(const std::string &path) {
    char buf[128];
    return std::string(readSmallPath(path, buf, sizeof(buf)));
}

std::vector<std::string> listDirNames(const char *path) {
    std::vector<std::string> names;
    DIR *dir = opendir(path);
    if (!dir) return names;
    while (const dirent *entry = readdir(dir)) {
        if (entry->d_name[0] == '.' &&
            (entry->d_name[1] == '\0' || (entry->d_name[1] == '.' && entry->d_name[2] == '\0')))
            continue;
        names.emplace_back(entry->d_name);
    }
    closedir(dir);
    std::sort(names.begin(), names.end());
    return names;
}
SystemControlService::Options onlyListen(bool ime) {
    SystemControlService::Options options;
    // The one service that is always there has the rest
    options.sysfs = options.stateDir = "/nonexistent";
    options.systemBus = false;
    options.watchIme = ime;
    options.watchAudio = !ime;
    return options;
}

SystemControlService::Options listenToNeither() {
    SystemControlService::Options options;
    options.watchIme = options.watchAudio = false;
    return options;
}
} // namespace

Model::Model(uiui::wayland::EventLoop &loop)
    : system(listenToNeither()), loop_(loop), glassSender_([this](const std::string &lua, GlassTintSender::Done done) {
          if (!writeGlassTint(glassTintPath(), glassTint_) && *alive_) {
              failure = "리퀴드 글라스 설정을 저장하지 못했어요";
              refreshSoon();
          }
          // Nobody is told when it fails: without the plugin the value waits in its file
          processes_.run({"hyprctl", "repl", lua}, [this, done = std::move(done)](const ProcessResult &) {
              local_.after(kGlassPauseMs, done);
          }, plainLocale(2000));
      }) {}

Model::~Model() {
    *alive_ = false;
}

Model::Listener::Listener(uiui::wayland::EventLoop &loop, To what) : service(onlyListen(what == To::Ime)) {
    service.start();
    watch = loop.watch(service.fd(), EPOLLIN, [this](uint32_t) { service.dispatch(); });
}

// Starts what the section needs, and ends what nobody needs any more
void Model::listen() {
    if (needsIme() && !imeListener_) {
        imeListener_ = std::make_unique<Listener>(loop_, Listener::To::Ime);
        auto &service = imeListener_->service;
        service.imeChanged.connect([this, &service] {
            cancel(std::exchange(imeFirstTimer_, 0));
            imeReported(service.ime());
        });
        cancel(std::exchange(imeFirstTimer_, 0));
        imeFirstTimer_ = after(kFirstReportMs, [this] {
            imeFirstTimer_ = 0;
            if (imeListener_ && imeListener_->service.ime() != ime_) imeReported(imeListener_->service.ime());
        });
    }
    if (needsAudio() && !audioListener_) {
        audioListener_ = std::make_unique<Listener>(loop_, Listener::To::Audio);
        auto &service = audioListener_->service;
        const auto take = [this, &service] {
            cancel(std::exchange(audioFirstTimer_, 0));
            if (audio_ == service.audio()) return;
            audio_ = service.audio();
            if (section_ == Section::Sound) refreshSoon();
        };
        service.audioChanged.connect(take);
        service.failed.connect([this](const std::string &what) { failed(what); });
        cancel(std::exchange(audioFirstTimer_, 0));
        audioFirstTimer_ = after(kFirstReportMs, [this] {
            audioFirstTimer_ = 0;
            if (!audioListener_ || audioListener_->service.audio() == audio_) return;
            audio_ = audioListener_->service.audio();
            if (section_ == Section::Sound) refreshSoon();
        });
    }
    if ((imeListener_ && !needsIme()) || (audioListener_ && !needsAudio())) {
        cancel(std::exchange(lingerTimer_, 0));
        lingerTimer_ = after(kListenerLingerMs, [this] {
            lingerTimer_ = 0;
            if (!needsIme()) {
                cancel(std::exchange(imeFirstTimer_, 0));
                imeListener_.reset();
            }
            if (!needsAudio()) {
                cancel(std::exchange(audioFirstTimer_, 0));
                audioListener_.reset();
            }
        });
    } else if (lingerTimer_) {
        cancel(std::exchange(lingerTimer_, 0));
    }
}

void Model::failed(const std::string &what) {
    failure = "적용하지 못했어요 · " + what;
    refreshSoon();
}

void Model::imeReported(const ImeState &next) {
    const bool changedIme = ime_ != next;
    ime_ = next;
    if (ime_.running && !imeModeToRestore_.empty()) {
        // hanul-ime starts in English
        cancel(std::exchange(imeReturnTimer_, 0));
        const auto mode = std::exchange(imeModeToRestore_, {});
        if (ime_.mode != mode) system.setIme(mode);
        listen();
    }
    if (section_ == Section::Keyboard) {
        if (changedIme || !imeKnown) readImeUnit();
        if (changedIme) refreshSoon();
    }
}

void Model::refreshSoon() {
    if (entering_ || std::exchange(refreshPending_, true)) return;
    loop_.post([this, alive = alive_] {
        if (!*alive) return;
        refreshPending_ = false;
        if (changed) changed();
    });
}

void Model::readInitialBrightness() {
    const auto devices = listDirNames("/sys/class/backlight");
    if (devices.empty()) return;
    const int dirFd = open(("/sys/class/backlight/" + devices.front()).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirFd < 0) return;
    const auto now = readSysNumberAt(dirFd, "brightness");
    const auto max = readSysNumberAt(dirFd, "max_brightness");
    close(dirFd);
    if (now && max && *max > 0) {
        initialBrightness_ = {true, std::clamp(double(*now) / double(*max), 0.0, 1.0)};
    }
}

void Model::readInitialBattery() {
    BatteryState next;
    const auto supplies = listDirNames("/sys/class/power_supply");
    char wordBuf[64];
    for (const std::string &name : supplies) {
        const int dirFd = open(("/sys/class/power_supply/" + name).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dirFd < 0) continue;
        const std::string_view type = readSysWordAt(dirFd, "type", wordBuf, sizeof(wordBuf));
        if (type == "Mains" || type == "USB") {
            next.onAcPower = next.onAcPower || readSysNumberAt(dirFd, "online").value_or(0) == 1;
            close(dirFd);
            continue;
        }
        if (type != "Battery" || next.available || readSysWordAt(dirFd, "scope", wordBuf, sizeof(wordBuf)) == "Device" ||
            readSysNumberAt(dirFd, "present").value_or(1) == 0) {
            close(dirFd);
            continue;
        }
        next.available = true;
        next.percent = int(std::clamp<int64_t>(readSysNumberAt(dirFd, "capacity").value_or(0), 0, 100));
        const std::string_view status = readSysWordAt(dirFd, "status", wordBuf, sizeof(wordBuf));
        next.status = status == "Charging"     ? BatteryState::Status::Charging
                    : status == "Discharging"  ? BatteryState::Status::Discharging
                    : status == "Not charging" ? BatteryState::Status::NotCharging
                    : status == "Full"         ? BatteryState::Status::Full
                                               : BatteryState::Status::Unknown;
        next.cycleCount = int(readSysNumberAt(dirFd, "cycle_count").value_or(0));
        const int64_t voltage = readSysNumberAt(dirFd, "voltage_now").value_or(0);
        const auto energy = [&](const char *energyFile, const char *chargeFile) {
            if (const auto uwh = readSysNumberAt(dirFd, energyFile)) return double(*uwh) / 1e6;
            const double uah = double(readSysNumberAt(dirFd, chargeFile).value_or(0));
            return uah * double(voltage) / 1e12;
        };
        next.energyWh = energy("energy_now", "charge_now");
        next.energyFullWh = energy("energy_full", "charge_full");
        next.energyDesignWh = energy("energy_full_design", "charge_full_design");
        if (const auto power = readSysNumberAt(dirFd, "power_now")) {
            const BatteryPower decoded = decodeBatteryPower(*power, voltage);
            next.watts = decoded.watts;
            next.wattsCorrected = decoded.corrected;
        } else if (const auto current = readSysNumberAt(dirFd, "current_now")) {
            const double watts = std::fabs(double(*current)) * double(voltage) / 1e12;
            if (watts <= 150.0) next.watts = watts;
        }
        close(dirFd);
    }
    initialBattery_ = std::move(next);
}

// inputs.lua has the settings of both
static bool usesInputs(Section section) {
    return section == Section::Keyboard || section == Section::Trackpad;
}

void Model::prepareInitial(Section section, std::optional<bool> forcedDark,
                           const std::vector<uiui::wayland::OutputInfo> &outputs) {
    section_ = section;
    entering_ = true;
    const auto stateDir = paths::stateDir();
    if (forcedDark) {
        forcedDark_ = true;
        dark_ = *forcedDark;
    } else {
        dark_ = readSysWord(stateDir + "/system-theme") == "dark";
    }
    initialBarPrefs_ = BarPrefs::load(stateDir);
    lastBarPrefs_ = initialBarPrefs_;
    switch (section) {
        case Section::Display: {
            readInitialBrightness();
            glassTint_ = readGlassTint(glassTintPath());
            for (const auto &out : outputs) {
                if (out.pixelSize.width > 0 && out.pixelSize.height > 0) {
                    char text[64];
                    std::snprintf(text, sizeof(text), "%d × %d, %.4g배", out.pixelSize.width, out.pixelSize.height,
                                  out.scale > 0 ? out.scale : 1.0);
                    initialDisplaySummary_ = text;
                    lastDisplaySummary_ = initialDisplaySummary_;
                    break;
                }
            }
            break;
        }
        case Section::Keyboard:
        case Section::Trackpad: readInputs(); break;
        case Section::Battery: readInitialBattery(); break;
        case Section::About: readMachine(false); break;
        default: break;
    }
    entering_ = false;
}

void Model::startDeferred() {
    if (servicesStarted_) return;
    servicesStarted_ = true;

    const bool prevDark = dark_;
    system.start();
    hyprland.start();
    if (!forcedDark_) dark_ = !system.lightMode();
    lastBarPrefs_ = system.barPrefs();
    lastLayout_ = hyprland.layout();

    system.themeChanged.connect([this] { readTheme(); });
    system.networkChanged.connect([this] {
        const bool on = system.network().wifiEnabled;
        // Not for the first reading: the section has asked for the list itself
        if (on && wifiWasOn_ == false && section_ == Section::Network) {
            after(kWifiWarmUpMs, [this] {
                if (section_ == Section::Network && system.network().wifiEnabled) scanWifi(true);
            });
        } else if (!on) {
            networks.clear();
        }
        wifiWasOn_ = on;
        if (section_ == Section::Network) refreshSoon();
    });
    // Read once at the start, for a section that opens before its listener has said anything
    system.audioChanged.connect([this] {
        if (audioListener_ || audio_ == system.audio()) return;
        audio_ = system.audio();
        if (section_ == Section::Sound) refreshSoon();
    });
    system.brightnessChanged.connect([this] {
        if (section_ == Section::Display) refreshSoon();
    });
    // Corner changes affect the window's own buttons on every page; bar edge/auto-hide only affect Display
    system.prefsChanged.connect([this] {
        const auto &now = system.barPrefs();
        const bool cornerChanged = now.windowControlsCorner != lastBarPrefs_.windowControlsCorner;
        const bool barChanged = now.edge != lastBarPrefs_.edge || now.autoHide != lastBarPrefs_.autoHide;
        lastBarPrefs_ = now;
        if (cornerChanged || (barChanged && section_ == Section::Display)) refreshSoon();
    });
    system.bluetoothChanged.connect([this] {
        if (section_ == Section::Bluetooth) refreshSoon();
    });
    system.batteryChanged.connect([this] {
        if (section_ == Section::Battery) refreshSoon();
    });
    system.powerProfileChanged.connect([this] {
        if (section_ == Section::Battery) refreshSoon();
    });
    system.failed.connect([this](const std::string &what) { failed(what); });
    hyprland.changed.connect([this] {
        if (const bool now = windowMaximized(); std::exchange(wasMaximized_, now) != now) refreshSoon();
        if (section_ == Section::Windows) {
            if (const auto &layout = hyprland.layout(); layout != lastLayout_) {
                lastLayout_ = layout;
                refreshSoon();
            }
        } else if (section_ == Section::Display) {
            const auto summary = displaySummary();
            if (summary != lastDisplaySummary_) {
                lastDisplaySummary_ = summary;
                refreshSoon();
            }
        }
    });
    hyprland.event.connect([this](const std::string &name, const std::string &) {
        if (name == "configreloaded") configReloaded();
    });
    hyprland.actionFailed.connect([this](const std::string &why) {
        windowsStatus = "적용하지 못했어요: " + std::string(trim(why));
        if (section_ == Section::Windows) refreshSoon();
    });

    const auto attach = [this](auto &source) {
        watches_.push_back(loop_.watch(source.fd(), EPOLLIN, [&source](uint32_t) { source.dispatch(); }));
    };
    attach(system);
    attach(hyprland);
    attach(local_);

    enterAsync(section_);

    bool needsRefresh = dark_ != prevDark || !(system.barPrefs() == initialBarPrefs_);
    if (section_ == Section::Display) {
        needsRefresh = needsRefresh || !(system.brightness() == initialBrightness_);
    } else if (section_ == Section::Battery) {
        needsRefresh = needsRefresh || !(system.battery() == initialBattery_);
    }
    if (needsRefresh) refreshSoon();
}

void Model::ensureAgentStarted() {
    if (agentStarted_) return;
    agentStarted_ = true;
    agent.start();
    agent.changed.connect([this] {
        if (agent.online() && !agentWasOnline_ && section_ == Section::Agent) loadAudit();
        agentWasOnline_ = agent.online();
        if (section_ == Section::Agent) refreshSoon();
    });
    watches_.push_back(loop_.watch(agent.fd(), EPOLLIN, [this](uint32_t) { agent.dispatch(); }));
}

void Model::ensureInputsWatched() {
    if (inputsWatched_) return;
    inputsWatched_ = true;
    const std::filesystem::path inputsPath(inputsConfigPath());
    files_.add(inputsPath.parent_path(), [this, name = inputsPath.filename().string()](const std::string &file) {
        if (file == name && usesInputs(section_)) readInputs();
    });
}

void Model::enterAsync(Section section) {
    listen();
    switch (section) {
        case Section::Display:
            if (!fontQueried_) {
                fontQueried_ = true;
                processes_.run({"gsettings", "get", "org.gnome.desktop.interface", "font-name"}, [this](const ProcessResult &r) {
                    std::string name(trim(r.out));
                    std::erase(name, '\'');
                    if (r.ok() && name != fontName) {
                        fontName = std::move(name);
                        if (section_ == Section::Display) refreshSoon();
                    }
                });
            }
            break;
        case Section::Network:
            if (!system.network().available || system.network().wifiEnabled) scanWifi(false);
            break;
        case Section::Sound: break;
        case Section::Keyboard:
            ensureInputsWatched();
            readImeUnit();
            break;
        case Section::Trackpad: ensureInputsWatched(); break;
        case Section::Bluetooth: followBluetoothSound(true); break;
        case Section::Battery: break;
        case Section::Windows:
            lastLayout_ = hyprland.layout();
            readWindowOptions();
            hyprland.update();
            break;
        case Section::Agent:
            ensureAgentStarted();
            askBridge();
            loadAudit();
            break;
        case Section::LumenId: readLumenId(); break;
        case Section::About: readMachine(true); break;
    }
}

void Model::enter(Section section, bool initial) {
    section_ = section;
    failure.clear();
    wifiStatus.clear();
    bluetoothStatus.clear();
    imeStatus.clear();
    inputsStatus.clear();
    windowsStatus.clear();
    lumenIdStatus.clear();
    copyStatus.clear();
    if (section != Section::Bluetooth) followBluetoothSound(false);
    closeScan();
    std::erase_if(hungUp_, [](const auto &process) { return process->exited(); });
    if (initial) return;
    entering_ = true;
    startDeferred();
    if (usesInputs(section)) readInputs();
    if (section == Section::Display) glassTint_ = readGlassTint(glassTintPath());
    enterAsync(section);
    entering_ = false;
}

// ---- Appearance ----

void Model::readTheme() {
    forcedDark_ = false;
    const bool next = !system.lightMode();
    if (dark_ == next) return;
    dark_ = next;
    refreshSoon();
}

void Model::setDark(bool dark) {
    startDeferred();
    forcedDark_ = false;
    dark_ = dark;
    if (dark == system.lightMode()) {
        // system-theme reloads Hyprland
        keepLayoutOverReload([this, dark] { system.setLightMode(!dark); });
    }
    refreshSoon();
}

void Model::setBrightness(double value) {
    startDeferred();
    system.setBrightness(value);
}

void Model::setGlassTint(double value) {
    startDeferred();
    value = std::clamp(value, 0., 1.);
    if (glassTintText(value) == glassTintText(glassTint_)) {
        glassTint_ = value;
        return;
    }
    glassTint_ = value;
    glassSender_.set(value);
    refreshSoon();
}

void Model::setBarEdge(const std::string &edge) {
    startDeferred();
    auto prefs = system.barPrefs();
    prefs.edge = edge;
    system.setBarPrefs(prefs);
}

void Model::setBarAutoHide(bool on) {
    startDeferred();
    auto prefs = system.barPrefs();
    prefs.autoHide = on;
    system.setBarPrefs(prefs);
}

void Model::setWindowControlsCorner(const std::string &corner) {
    startDeferred();
    auto prefs = system.barPrefs();
    prefs.windowControlsCorner = corner;
    system.setBarPrefs(prefs);
    // The native shell reads its own file
    system.setPref("windowControlsCorner", corner);
    // Other programs: the files for those that start later, the key for those that are running
    const std::string layout = buttonLayout(corner);
    windowsStatus = writeButtonLayout(paths::configDir(), layout) ? "" : "GTK 설정 파일을 바꾸지 못했어요";
    processes_.run({"gsettings", "set", "org.gnome.desktop.wm.preferences", "button-layout", layout}, [this](const ProcessResult &r) {
        if (r.ok()) return;
        windowsStatus = "앱에 창 버튼 위치를 알리지 못했어요: " + reasonOf(r);
        refreshSoon();
    });
    // Titlebars drawn by the window-buttons plugin. Without it there is nobody to tell.
    processes_.run({"hyprctl", "eval", "pcall(function() require('config.windowbuttons').sync() end)"}, [](const ProcessResult &) {});
}

bool Model::windowMaximized() const {
    return std::ranges::any_of(hyprland.windows(), [](const HyprWindow &w) { return w.pid == getpid() && w.maximized; });
}

bool Model::minimizeWindow() {
    const auto &windows = hyprland.windows();
    const auto own = std::ranges::find_if(windows, [](const HyprWindow &w) { return w.pid == getpid(); });
    return own != windows.end() && hyprland.parkToBubble(own->address);
}

std::string Model::displaySummary() const {
    const auto &monitors = hyprland.monitors();
    if (monitors.empty()) return initialDisplaySummary_;
    const auto focused = std::ranges::find_if(monitors, [](const HyprMonitor &m) { return m.focused; });
    const auto &monitor = focused == monitors.end() ? monitors.front() : *focused;
    char text[64];
    std::snprintf(text, sizeof(text), "%d × %d, %.4g배", monitor.width, monitor.height, monitor.scale);
    return text;
}

// ---- Network ----

void Model::scanWifi(bool rescan) {
    if (scanning) {
        // The list on its way may be older than what this one is asked for
        if (!rescan) scanAgain_ = true;
        return;
    }
    if (rescan) wifiStatus.clear();
    scanning = true;
    rescanning = rescan;
    refreshSoon();
    // Which networks have a profile: nmcli lists access points without saying so
    static constexpr const char *saved =
        "nmcli -t -f UUID,TYPE connection show | sed -n 's/:802-11-wireless$//p' | "
        "while read -r id; do nmcli -g 802-11-wireless.ssid -e no connection show \"$id\"; done";
    processes_.run({"sh", "-c", saved}, [this, rescan](const ProcessResult &result) {
        const auto lines = split(result.out, '\n');
        const std::set<std::string> known(lines.begin(), lines.end());
        system.listWifi(rescan, [this, known](bool ok, std::vector<WifiNetwork> found) {
            scanning = rescanning = false;
            networksKnown = true;
            if (!ok) {
                wifiStatus = "네트워크 목록을 가져오지 못했어요";
            } else {
                networks.clear();
                for (const auto &n : found) {
                    networks.push_back({n.ssid, n.signal, !n.security.empty() && n.security != "--", known.contains(n.ssid),
                                        n.connected});
                }
                std::ranges::stable_sort(networks, [](const Wifi &a, const Wifi &b) {
                    return std::pair(a.connected, a.saved) > std::pair(b.connected, b.saved);
                });
            }
            if (section_ == Section::Network) refreshSoon();
            if (std::exchange(scanAgain_, false) && section_ == Section::Network) scanWifi(false);
        });
    }, plainLocale());
}

void Model::connectWifi(const Wifi &network) {
    if (!wifiTarget.empty()) return;
    refreshSoon();
    if (network.connected) {
        wifiStatus = "이미 '" + network.ssid + "'에 연결되어 있어요";
        return;
    }
    // Without a password nmcli would only fail, and could leave a broken profile behind
    if (network.secured && !network.saved) {
        wifiStatus = "'" + network.ssid + "'은(는) 비밀번호가 필요한 새 네트워크예요. 터미널에서 nmtui로 한 번 등록하면 "
                     "여기서 바로 연결할 수 있어요";
        return;
    }
    wifiTarget = network.ssid;
    wifiStatus = "'" + network.ssid + "'에 연결하는 중…";
    system.connectWifi(network.ssid, [this, ssid = network.ssid](bool ok, const std::string &message) {
        wifiStatus = ok ? "'" + ssid + "'에 연결했어요" : "'" + ssid + "'에 연결하지 못했어요: " + message;
        wifiTarget.clear();
        scanWifi(false);
        refreshSoon();
    });
}

void Model::toggleBluetoothDevice(const BluetoothDevice &device) {
    if (!bluetoothBusy.insert(device.address).second) return;
    bluetoothStatus.clear();
    refreshSoon();
    const bool connect = !device.connected;
    system.connectBluetooth(device.address, connect, [this, device, connect](bool ok) {
        bluetoothBusy.erase(device.address);
        const auto name = device.name.empty() ? device.address : device.name;
        if (!ok) bluetoothStatus = "'" + name + "'" + (connect ? "에 연결하지 못했어요" : "의 연결을 끊지 못했어요");
        refreshSoon();
    });
}

// `pactl subscribe` tells when a card appears, goes or has changed its profile
void Model::followBluetoothSound(bool follow) {
    if (!follow) {
        if (cardEvents_) processes_.kill(std::exchange(cardEvents_, 0));
        cancel(std::exchange(codecSwitchTimer_, 0));
        bluetoothSound.clear();
        codecTarget.clear();
        ++codecSwitch_;
        return;
    }
    if (!cardEvents_) {
        ProcessOptions options = plainLocale(0);
        cardEvents_ = processes_.stream({"pactl", "subscribe"}, [this](std::string_view line) {
            if (line.find(" on card ") != std::string_view::npos) readBluetoothSound();
        }, [this](const ProcessResult &r) {
            cardEvents_ = 0;
            if (!r.started) return; // there is no pactl, and there will be none in a moment
            // The sound server went away. It comes back when it was only restarted
            after(3000, [this] {
                if (section_ == Section::Bluetooth) followBluetoothSound(true);
            });
        }, options);
    }
    readBluetoothSound();
}

void Model::readBluetoothSound() {
    if (readingSound_) {
        readSoundAgain_ = true;
        return;
    }
    readingSound_ = true;
    processes_.run({"pactl", "-f", "json", "list", "cards"}, [this](const ProcessResult &r) {
        readingSound_ = false;
        if (section_ != Section::Bluetooth) {
            readSoundAgain_ = false;
            return;
        }
        if (std::exchange(readSoundAgain_, false)) readBluetoothSound();
        auto next = r.ok() ? parseBluetoothSound(r.out) : std::vector<BluetoothSound>{};
        if (next == bluetoothSound) return;
        bluetoothSound = std::move(next);
        if (!codecTarget.empty()) {
            // PipeWire names the new profile once the device plays with it, or goes back to one that works
            const auto card = std::ranges::find(bluetoothSound, codecCard_, &BluetoothSound::card);
            const auto *now = card == bluetoothSound.end() ? nullptr : card->active();
            if (card == bluetoothSound.end()) codecSettled("코덱을 바꾸는 동안 연결이 끊겼어요");
            else if (now && now->name == codecName_) codecSettled("");
        }
        refreshSoon();
    }, plainLocale(5000));
}

const BluetoothSound *Model::soundOf(const std::string &address) const {
    const auto found = std::ranges::find(bluetoothSound, address, &BluetoothSound::address);
    return found == bluetoothSound.end() ? nullptr : &*found;
}

void Model::setBluetoothCodec(const BluetoothSound &sound, const BluetoothCodec &codec) {
    if (!codecTarget.empty() || codec.active) return;
    codecTarget = codec.profile;
    codecCard_ = sound.card;
    codecName_ = codec.name;
    bluetoothStatus.clear();
    refreshSoon();
    const auto turn = ++codecSwitch_;
    // The session manager remembers what is chosen this way for the next connection
    processes_.run({"pactl", "set-card-profile", sound.card, codec.profile}, [this, turn](const ProcessResult &r) {
        if (turn != codecSwitch_ || codecTarget.empty()) return;
        if (!r.ok()) codecSettled("코덱을 바꾸지 못했어요: " + reasonOf(r));
        else readBluetoothSound();
    }, plainLocale(5000));
    cancel(std::exchange(codecSwitchTimer_, 0));
    codecSwitchTimer_ = after(kCodecSwitchMs, [this, turn] {
        codecSwitchTimer_ = 0;
        if (turn == codecSwitch_ && !codecTarget.empty()) codecSettled("기기가 " + codecName_ + " 코덱으로 바꾸지 않았어요");
    });
}

void Model::codecSettled(const std::string &message) {
    cancel(std::exchange(codecSwitchTimer_, 0));
    codecTarget.clear();
    ++codecSwitch_;
    bluetoothStatus = message;
    refreshSoon();
}

// ---- Input ----

void Model::readImeUnit() {
    if (readingImeUnit_) {
        readImeUnitAgain_ = true;
        return;
    }
    readingImeUnit_ = true;
    processes_.run({"systemctl", "--user", "show", "-p", "ActiveState,UnitFileState", kImeUnit}, [this](const ProcessResult &r) {
        readingImeUnit_ = false;
        const bool again = std::exchange(readImeUnitAgain_, false);
        if (r.ok() && !imeBusy_) {
            const bool nextActive = lineOf(r.out, "ActiveState=") == "active";
            const bool nextEnabled = lineOf(r.out, "UnitFileState=") == "enabled";
            if (!imeKnown || imeActive != nextActive || imeEnabled != nextEnabled) {
                imeKnown = true;
                imeActive = nextActive;
                imeEnabled = nextEnabled;
                if (section_ == Section::Keyboard) refreshSoon();
            }
        }
        if (again && section_ == Section::Keyboard) readImeUnit();
    }, plainLocale(5000));
}

void Model::setImeEnabled(bool enabled) {
    imeEnabled = enabled; // corrected below when systemctl refuses
    imeBusy_ = true;
    imeStatus.clear();
    refreshSoon();
    processes_.run({"systemctl", "--user", enabled ? "enable" : "disable", kImeUnit}, [this](const ProcessResult &r) {
        imeBusy_ = false;
        if (!r.ok()) imeStatus = "자동 실행을 바꾸지 못했어요: " + reasonOf(r);
        readImeUnit();
        refreshSoon();
    }, plainLocale());
}

void Model::restartIme() {
    if (imeRestarting) return;
    imeRestarting = true;
    imeStatus.clear();
    imeModeToRestore_ = ime_.running ? ime_.mode : "";
    refreshSoon();
    processes_.run({"systemctl", "--user", "restart", kImeUnit}, [this, turn = ++imeRestart_](const ProcessResult &r) {
        imeRestarting = false;
        if (!r.ok()) imeModeToRestore_.clear();
        cancel(std::exchange(imeReturnTimer_, 0));
        imeReturnTimer_ = after(kImeReturnMs, [this, turn] {
            imeReturnTimer_ = 0;
            if (turn != imeRestart_ || imeRestarting) return;
            imeModeToRestore_.clear();
            listen();
        });
        imeStatus = r.ok() ? "한글 입력기를 다시 시작했어요" : "다시 시작하지 못했어요: " + reasonOf(r);
        readImeUnit();
        refreshSoon();
    }, plainLocale());
}

void Model::readInputs() {
    const auto source = readFile(inputsConfigPath());
    const auto nextInputs = source ? std::optional(InputsConfig::parse(*source)) : std::nullopt;
    const std::string nextStatus = source ? inputsStatus : "inputs.lua를 읽지 못했어요";
    if (inputs == nextInputs && inputsStatus == nextStatus) return;
    inputs = nextInputs;
    inputsStatus = nextStatus;
    refreshSoon();
}

void Model::setInput(InputKey key, const std::string &value) {
    // Hyprland may read the file as soon as it changes, so the layout is asked for before
    keepLayoutOverReload([this, key, value] { saveInput(key, value); });
}

void Model::saveInput(InputKey key, const std::string &value) {
    const auto result = writeInput(inputsConfigPath(), key, value);
    switch (result) {
        case InputsWrite::Unchanged: break;
        case InputsWrite::NoFile: inputsStatus = "inputs.lua를 읽지 못했어요"; break;
        case InputsWrite::KeyNotFound: inputsStatus = "inputs.lua에서 이 설정을 찾지 못해서 바꾸지 않았어요"; break;
        case InputsWrite::WriteFailed: inputsStatus = "inputs.lua에 저장하지 못했어요"; break;
        case InputsWrite::Written:
            inputsStatus = "저장하는 중…";
            hyprland.request("reload", [this](bool ok, const std::string &reply) {
                if (!ok || trim(reply) != "ok") {
                    inputsStatus = "저장했지만 Hyprland가 다시 읽지 못했어요";
                    refreshSoon();
                    return;
                }
                hyprland.request("configerrors", [this](bool, const std::string &errors) {
                    const auto problem = trim(errors);
                    inputsStatus = problem.empty() ? "저장하고 바로 적용했어요"
                                                   : "저장했지만 Hyprland가 오류를 알렸어요: " + std::string(problem);
                    refreshSoon();
                });
            });
            break;
    }
    readInputs();
}

// ---- Windows ----

void Model::readWindowOptions() {
    if (readingWindowOptions_) return;
    readingWindowOptions_ = true;
    auto remaining = std::make_shared<int>(2);
    const auto read = [this, remaining](const char *name, std::optional<bool> Model::*value) {
        hyprland.request(std::string("j/getoption ") + name, [this, value, remaining](bool ok, const std::string &reply) {
            if (--(*remaining) == 0) readingWindowOptions_ = false;
            const auto json = ok ? Json::parse(reply) : std::nullopt;
            if (!json) return;
            std::optional<bool> next;
            if ((*json)["bool"].isBool()) {
                next = (*json)["bool"].boolean();
            } else if ((*json)["int"].isNumber()) {
                next = (*json)["int"].integer() != 0;
            }
            if (next && this->*value != next) {
                this->*value = next;
                if (section_ == Section::Windows) refreshSoon();
            }
        });
    };
    read("general:snap:enabled", &Model::snap);
    read("general:resize_on_border", &Model::resizeOnBorder);
}

void Model::setLayout(const std::string &layout) {
    windowsStatus.clear();
    hyprland.setLayout(layout);
    refreshSoon();
}

void Model::setSnap(bool on) {
    chosenOptions_.insert("snap");
    setWindowOption("windowSnap", snap, on);
}

void Model::setResizeOnBorder(bool on) {
    chosenOptions_.insert("resize");
    setWindowOption("resizeOnBorder", resizeOnBorder, on);
}

void Model::setWindowOption(const char *pref, std::optional<bool> &value, bool on) {
    value = on;
    windowsStatus.clear();
    system.setPref(pref, on);
    applyLua(windowOptionsLua({}));
    refreshSoon();
}

std::string Model::windowOptionsLua(const std::string &layout) const {
    std::string fields;
    const auto add = [&fields](const std::string &field) { fields += (fields.empty() ? "" : ", ") + field; };
    const auto word = [](bool on) { return std::string(on ? "true" : "false"); };
    if (chosenOptions_.contains("snap") && snap) add("snap = { enabled = " + word(*snap) + " }");
    if (chosenOptions_.contains("resize") && resizeOnBorder) add("resize_on_border = " + word(*resizeOnBorder));
    if (!layout.empty()) add("layout = \"" + layout + "\"");
    return fields.empty() ? "" : "hl.config({ general = { " + fields + " } })";
}

void Model::applyLua(const std::string &lua) {
    if (lua.empty()) return;
    hyprland.request("eval " + lua, [this](bool ok, const std::string &reply) {
        if (!ok || trim(reply) != "ok") windowsStatus = "적용하지 못했어요: " + std::string(trim(reply));
        readWindowOptions();
        hyprland.update();
    });
}

// Asks Hyprland itself: it does not announce a layout that something else has set.
void Model::keepLayoutOverReload(std::function<void()> then) {
    hyprland.request("j/getoption general:layout", [this, then = std::move(then)](bool ok, const std::string &reply) {
        const auto option = ok ? Json::parse(reply) : std::nullopt;
        layoutToKeep_ = option ? (*option)["str"].string() : "";
        keepLayoutUntil_ = std::chrono::steady_clock::now() + kKeepLayout;
        then();
    });
}

void Model::configReloaded() {
    const bool keeps = std::chrono::steady_clock::now() < keepLayoutUntil_;
    applyLua(windowOptionsLua(keeps ? layoutToKeep_ : ""));
}

// ---- Agent ----

void Model::loadAudit() {
    if (auditLoading) return;
    auditLoading = true;
    refreshSoon();
    agent.auditTail(kAuditLines, [this](bool ok, const Json &reply) {
        auditLoading = false;
        auditStatus = ok ? "" : "감사 로그를 읽지 못했어요: " + reply["error"].string("알 수 없는 오류");
        if (ok) {
            audit.clear();
            for (const auto &e : reply["entries"].items()) {
                AuditEntry entry;
                const auto time = e["ts"].string(); // 2026-12-29T22:15:09.441+09:00
                entry.time = time.size() >= 19 ? time.substr(11, 8) : "";
                entry.action = e["action"].string(e["raw"].string());
                entry.detail = e["error"].isString() ? e["error"].string() : argumentsOf(e["args"]);
                if (e["ok"].isBool()) entry.ok = e["ok"].boolean();
                audit.insert(audit.begin(), std::move(entry));
            }
        }
        refreshSoon();
    });
}

// Asks the MCP server itself, the way an agent would when it starts
void Model::askBridge() {
    static constexpr const char *script = R"(
printf '%s\n' '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"os-settings","version":"1"}}}' \
    '{"jsonrpc":"2.0","method":"notifications/initialized"}' '{"jsonrpc":"2.0","id":2,"method":"tools/list"}' \
    | timeout 5 "$1/os-bridge-mcp" 2>/dev/null | grep -o '"inputSchema"' | wc -l
)";
    const auto bin = paths::localBin();
    if (!askingBridge_ && bridgeTools <= 0) {
        askingBridge_ = true;
        processes_.run({"sh", "-c", script, "sh", bin}, [this](const ProcessResult &r) {
            askingBridge_ = false;
            const int next = std::max(0, std::atoi(r.out.c_str()));
            if (next != bridgeTools) {
                bridgeTools = next;
                if (section_ == Section::Agent) refreshSoon();
            }
        }, plainLocale(8000));
    }
    if (!askingA11y_) {
        askingA11y_ = true;
        processes_.run({bin + "/os-ctl", "a11y", "status"}, [this](const ProcessResult &r) {
            askingA11y_ = false;
            const auto json = Json::parse(r.out);
            const bool nextWorks = json && (*json)["ok"].boolean() && (*json)["busReachable"].boolean();
            const std::string nextA11y = !nextWorks                         ? "사용할 수 없음"
                                       : (*json)["appsEnabled"].boolean() ? "모든 앱에서 사용 가능"
                                                                          : "GTK 앱만 사용 가능";
            if (nextWorks != accessibilityWorks || nextA11y != accessibility) {
                accessibilityWorks = nextWorks;
                accessibility = nextA11y;
                if (section_ == Section::Agent) refreshSoon();
            }
        }, plainLocale(8000));
    }
}

// ---- Lumen ID ----

namespace {

constexpr const char *kLumenIdBin = "/usr/local/bin/lumen-id";

std::optional<Json> lastJsonLine(std::string_view out) {
    const auto lines = split(out, '\n');
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        const auto trimmed = trim(*it);
        if (trimmed.empty()) continue;
        if (auto parsed = Json::parse(trimmed)) return parsed;
    }
    return std::nullopt;
}

} // namespace

void Model::readLumenId() {
    if (readingLumenId_) {
        readLumenIdAgain_ = true;
        return;
    }
    readingLumenId_ = true;
    processes_.run({kLumenIdBin, "status", "--json"}, [this](const ProcessResult &r) {
        readingLumenId_ = false;
        const bool again = std::exchange(readLumenIdAgain_, false);
        const auto json = lastJsonLine(r.out);
        LumenIdState next;
        next.known = true;
        if (r.started && json && (*json)["ok"].boolean()) {
            next.daemonOnline = true;
            next.enabled = (*json)["enabled"].boolean();
            next.autoDismiss = (*json)["autoDismiss"].isBool() ? (*json)["autoDismiss"].boolean() : true;
            next.cameraAvailable = (*json)["cameraAvailable"].boolean();
            next.modelsReady = (*json)["modelsReady"].boolean();
            next.cameraName = (*json)["cameraName"].string();
            for (const auto &p : (*json)["profiles"].items()) {
                next.profiles.push_back({p["id"].string(), p["label"].string(), p["createdAt"].integer(), int(p["samples"].integer())});
            }
        }
        if (next != lumenId) {
            lumenId = std::move(next);
            if (section_ == Section::LumenId) refreshSoon();
        }
        if (again && section_ == Section::LumenId) readLumenId();
    }, plainLocale(5000));
}

void Model::setLumenIdEnabled(bool enabled) {
    if (lumenIdBusy) return;
    lumenId.enabled = enabled;
    lumenIdBusy = true;
    lumenIdStatus = "관리자 인증을 기다리는 중…";
    refreshSoon();
    processes_.run({"pkexec", kLumenIdBin, enabled ? "enable" : "disable", "--json"}, [this, enabled](const ProcessResult &r) {
        lumenIdBusy = false;
        const auto json = lastJsonLine(r.out);
        if (r.ok() && json && (*json)["ok"].boolean()) {
            lumenIdStatus = enabled ? "Lumen ID를 켰어요" : "Lumen ID를 껐어요";
        } else if (r.exitCode == 126 || r.exitCode == 127) {
            lumenIdStatus = "관리자 인증이 취소되었어요";
        } else {
            lumenIdStatus = "설정을 바꾸지 못했어요: " + reasonOf(r);
        }
        readLumenId();
        refreshSoon();
    }, plainLocale(30000));
}

void Model::setLumenIdAutoDismiss(bool autoDismiss) {
    if (lumenIdBusy) return;
    lumenId.autoDismiss = autoDismiss;
    lumenIdBusy = true;
    lumenIdStatus = "관리자 인증을 기다리는 중…";
    refreshSoon();
    processes_.run({"pkexec", kLumenIdBin, "auto-dismiss", autoDismiss ? "on" : "off", "--json"},
                   [this, autoDismiss](const ProcessResult &r) {
                       lumenIdBusy = false;
                       const auto json = lastJsonLine(r.out);
                       if (r.ok() && json && (*json)["ok"].boolean()) {
                           lumenIdStatus = autoDismiss ? "얼굴을 알아보면 바로 잠금이 풀려요"
                                                       : "얼굴을 알아본 뒤 키를 눌러 잠금을 풀어요";
                       } else if (r.exitCode == 126 || r.exitCode == 127) {
                           lumenIdStatus = "관리자 인증이 취소되었어요";
                       } else {
                           lumenIdStatus = "설정을 바꾸지 못했어요: " + reasonOf(r);
                       }
                       readLumenId();
                       refreshSoon();
                   }, plainLocale(30000));
}

void Model::deleteLumenId(const std::string &id) {
    // A choice that got lost must never turn into "all of them"
    if (!id.empty()) deleteFaces({"--id", id}, "얼굴을 삭제했어요");
}

void Model::deleteEveryLumenId() { deleteFaces({"--all"}, "등록된 얼굴을 모두 삭제했어요"); }

void Model::deleteFaces(std::vector<std::string> which, std::string done) {
    if (lumenIdBusy) return;
    lumenIdBusy = true;
    lumenIdStatus = "관리자 인증을 기다리는 중…";
    refreshSoon();
    std::vector<std::string> command{"pkexec", kLumenIdBin, "delete"};
    command.insert(command.end(), which.begin(), which.end());
    command.push_back("--json");
    processes_.run(command, [this, done = std::move(done)](const ProcessResult &r) {
        lumenIdBusy = false;
        const auto json = lastJsonLine(r.out);
        if (r.ok() && json && (*json)["ok"].boolean()) {
            lumenIdStatus = done;
        } else if (r.exitCode == 126 || r.exitCode == 127) {
            lumenIdStatus = "관리자 인증이 취소되었어요";
        } else {
            lumenIdStatus = "삭제하지 못했어요: " + reasonOf(r);
        }
        readLumenId();
        refreshSoon();
    }, plainLocale(30000));
}

void Model::startScan(LumenIdScan::Kind kind, std::string labelOverride) {
    if (lumenIdBusy || scan.running()) return;
    hangUpScan();
    lumenIdStatus.clear();
    scan = LumenIdScan::begin(kind);
    std::vector<std::string> command;
    if (kind == LumenIdScan::Kind::Enroll) {
        const std::string label = labelOverride.empty() ? nextLumenIdLabel(lumenId.profiles) : std::move(labelOverride);
        if (label.starts_with("안경 쓴 모습")) {
            scan.detail = "인증이 끝나면 안경을 쓴 상태로 카메라를 바라봐 주세요";
        }
        command = {"pkexec", kLumenIdBin, "enroll", "--label", label, "--json"};
    } else {
        command = {kLumenIdBin, "test", "--json"};
    }
    scanProcess_ = std::make_unique<LineProcess>(
        loop_, command,
        [this](std::string_view line) {
            if (!scan.take(line)) return;
            if (scan.phase == LumenIdScan::Phase::Done && scan.kind == LumenIdScan::Kind::Enroll) readLumenId();
            tellScan();
        },
        [this](int code, const std::string &errors) {
            scan.ended(code, errors);
            tellScan();
        }
    );
    tellScan();
    refreshSoon();
}

void Model::hangUpScan() {
    std::erase_if(hungUp_, [](const auto &process) { return process->exited(); });
    if (scanProcess_ && !scanProcess_->exited()) {
        scanProcess_->hangUp();
        hungUp_.push_back(std::move(scanProcess_)); // until it has ended
    }
    scanProcess_.reset();
}

void Model::closeScan() {
    hangUpScan();
    if (!scan.open()) return;
    scan = {};
    tellScan();
    refreshSoon();
}

void Model::tellScan() {
    if (scanChanged) scanChanged();
}

// ---- System ----

void Model::copy(const std::string &text) {
    // wl-copy stays behind to serve the clipboard, so it must not hold on to our pipes
    processes_.run({"sh", "-c", "exec wl-copy -- \"$1\" >/dev/null 2>&1", "sh", text}, [this](const ProcessResult &r) {
        copyStatus = r.ok() ? "기기 정보를 복사했어요" : "복사하지 못했어요";
        if (section_ == Section::About) refreshSoon();
    });
}

void Model::readMachine(bool queryCompositor) {
    std::string compositor;
    for (const auto &[label, value] : machine) {
        if (label == "컴포지터") compositor = value;
    }
    machine.clear();
    machine.emplace_back("모델", trim(readFile("/sys/class/dmi/id/product_name").value_or("")));
    std::string os = lineOf(readFile("/etc/os-release").value_or(""), "PRETTY_NAME=");
    std::erase(os, '"');
    machine.emplace_back("운영체제", os);
    utsname kernel{};
    machine.emplace_back("커널", uname(&kernel) == 0 ? kernel.release : "");
    machine.emplace_back("컴포지터", compositor);
    const auto meminfo = readFile("/proc/meminfo").value_or("");
    const double total = std::atof(lineOf(meminfo, "MemTotal:").c_str()) * 1024;
    const double available = std::atof(lineOf(meminfo, "MemAvailable:").c_str()) * 1024;
    machine.emplace_back("메모리", gib(total - available, 1) + " / " + gib(total, 1) + " GiB 사용");
    struct statvfs disk{};
    if (statvfs("/", &disk) == 0) {
        const double unit = double(disk.f_frsize), size = double(disk.f_blocks) * unit;
        machine.emplace_back("디스크 (/)", gib(size - double(disk.f_bfree) * unit, 0) + " / " + gib(size, 0) + " GiB 사용");
    }
    if (!queryCompositor || !compositor.empty()) return;
    hyprland.request("version", [this](bool ok, const std::string &reply) {
        // "Hyprland 0.57.2 built from …"
        const auto words = split(reply.substr(0, reply.find('\n')), ' ');
        if (!ok || words.size() < 2) return;
        for (auto &[label, value] : machine) {
            if (label == "컴포지터") value = words[0] + " " + words[1];
        }
        if (section_ == Section::About) refreshSoon();
    });
}
