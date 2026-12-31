#include "os_shell/core/shell_commands.hpp"

#include "os_shell/core/snap_preview_panel.hpp"

#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <string_view>

namespace os_shell::core {
namespace {

constexpr double kVolumeStep = 0.05;
constexpr int kBrightnessStep = 5;
// Key presses closer than this build on each other instead of on a brightness that is not up to date yet
constexpr double kPressSeconds = 0.6;
// How long peekBar shows the bar: long enough to be seen, and never as good as for ever
constexpr double kPeekMs = 2000, kMinPeekMs = 200, kMaxPeekMs = 15000;

std::optional<double> number(std::string_view text) {
    double value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value)) return std::nullopt;
    return value;
}

std::optional<int> integer(std::string_view text) {
    const auto value = number(text); // hmp.lua and QML's `real` arguments may have a fraction
    if (!value || !(std::abs(*value) < 1e6)) return std::nullopt;
    return int(std::floor(*value));
}

IpcReply unavailable(const char *what) {
    return IpcReply::failure(std::string(what) + " is not available");
}

template <typename Action, typename... Args>
IpcReply call(const Action &action, const char *what, Args &&...args) {
    if (!action) return unavailable(what);
    action(std::forward<Args>(args)...);
    return {};
}

} // namespace

ShellCommands::ShellCommands(const ShellServices &services, const ShellActions &actions, Hooks hooks)
    : services_(services), actions_(actions), hooks_(std::move(hooks)) {}

IpcReply ShellCommands::togglePanel(PanelId panel) {
    return call(actions_.togglePanel, "this panel", panel);
}

IpcReply ShellCommands::window(bool accepted) {
    return accepted ? IpcReply{} : IpcReply::failure("there is no window to act on");
}

// ---- Sound and brightness ----

void ShellCommands::showVolume() {
    if (!actions_.showOsd) return;
    const auto &audio = services_.system->audio();
    const char *symbol = audio.muted || audio.volume <= 0.005 ? "speaker.slash.fill"
                         : audio.volume < 0.34                ? "speaker.wave.1.fill"
                         : audio.volume < 0.67                ? "speaker.wave.2.fill"
                                                              : "speaker.wave.3.fill";
    actions_.showOsd(symbol, "음량", std::clamp(audio.volume, 0.0, 1.0), audio.muted);
}

void ShellCommands::showBrightness(double value) {
    if (actions_.showOsd) {
        actions_.showOsd(value < 0.34 ? "sun.min.fill" : "sun.max.fill", "밝기", std::clamp(value, 0.0, 1.0), false);
    }
}

IpcReply ShellCommands::volume(double delta) {
    if (!services_.system || !services_.system->audio().available) return unavailable("sound");
    services_.system->adjustVolume(delta); // the new value is there at once
    showVolume();
    return {};
}

IpcReply ShellCommands::mute() {
    if (!services_.system || !services_.system->audio().available) return unavailable("sound");
    services_.system->toggleMute();
    showVolume();
    return {};
}

IpcReply ShellCommands::brightness(int percentagePoints) {
    auto *system = services_.system;
    if (!system || !system->brightness().available) return unavailable("a backlight");
    // brightnessctl answers later. The OSD shows where this and the presses just before it will lead.
    const double now = uiui::wayland::monotonicSeconds();
    const double from = now < pressedUntil_ ? brightnessTarget_ : system->brightness().value;
    brightnessTarget_ = std::clamp(from + percentagePoints / 100.0, std::min(from, 0.05), 1.0);
    pressedUntil_ = now + kPressSeconds;
    showBrightness(brightnessTarget_);
    system->adjustBrightness(percentagePoints);
    return {};
}

// ---- Dispatch ----

IpcReply ShellCommands::run(const std::vector<std::string> &words) {
    const std::string &name = words.at(0);
    auto *hypr = services_.hypr;
    const auto isOpen = [this](PanelId panel) { return hooks_.isPanelOpen && hooks_.isPanelOpen(panel); };

    if (name == "ping") return IpcReply::success("pong");
    if (name == "status") return IpcReply::success(status());
    if (name == "quit") return call(hooks_.quit, "quitting");
    if (name == "reloadTheme") {
        if (!services_.system && !hooks_.reloadTheme) return unavailable("the theme");
        if (services_.system) services_.system->refresh();
        if (hooks_.reloadTheme) hooks_.reloadTheme();
        return {};
    }

    if (name == "toggleStartMenu") return togglePanel(PanelId::StartMenu);
    if (name == "toggleLauncher") return togglePanel(PanelId::Launcher);
    if (name == "toggleControlCenter") return togglePanel(PanelId::ControlCenter);
    if (name == "toggleQuickAgent") return togglePanel(PanelId::QuickAgent);
    if (name == "toggleAgentHub") return togglePanel(PanelId::AgentHub);
    if (name == "toggleSessionMenu") return togglePanel(PanelId::SessionMenu);
    if (name == "toggleSettings") return call(actions_.openSettings, "the settings app");
    if (name == "toggleAppDrawer" && isOpen(PanelId::StartMenu)) return togglePanel(PanelId::StartMenu);
    if (name == "toggleAppDrawer" || name == "openAppDrawer") {
        return call(actions_.openStartMenu, "the start menu", true);
    }
    if (name == "closeAppDrawer") {
        return isOpen(PanelId::StartMenu) ? togglePanel(PanelId::StartMenu)
               : hooks_.isPanelOpen       ? IpcReply{}
                                          : call(actions_.closeAllPopups, "closing panels");
    }
    if (name == "toggleExpose") {
        return isOpen(PanelId::Overview) ? togglePanel(PanelId::Overview)
                                         : call(actions_.openOverview, "the overview", false);
    }
    if (name == "openOverview") {
        if (words.size() > 1 && words[1] != "all") return IpcReply::failure("usage: openOverview [all]");
        return call(actions_.openOverview, "the overview", words.size() > 1);
    }
    if (name == "openSpatialRing") {
        const auto x = integer(words.at(1)), y = integer(words.at(2));
        if (!x || !y) return IpcReply::failure("usage: openSpatialRing <x> <y>");
        return call(actions_.openSpatialRing, "the spatial ring", *x, *y);
    }
    if (name == "setSnapPreview") {
        if (!isSnapPreviewZone(words.at(1))) return IpcReply::failure("unknown zone: " + words[1]);
        const auto reply = call(actions_.setSnapPreview, "the snap preview", words[1]);
        // The end of a drag, which Hyprland does not announce
        if (hypr && words[1] == "none") hypr->update();
        return reply;
    }

    if (name == "peekBar") {
        const auto ms = words.size() > 1 ? number(words[1]) : kPeekMs;
        if (!ms) return IpcReply::failure("usage: peekBar [ms]");
        const auto shown = std::chrono::milliseconds(int(std::clamp(*ms, kMinPeekMs, kMaxPeekMs)));
        return call(hooks_.peekBar, "the bar", shown);
    }
    if (name == "revealDesktop") {
        if (words.size() > 1 && words[1] != "prepare") return IpcReply::failure("usage: revealDesktop [prepare]");
        return call(hooks_.revealDesktop, "the desktop", words.size() > 1);
    }
    if (name == "concealDesktop") return call(hooks_.concealDesktop, "the desktop");

    if (name == "volumeUp") return volume(kVolumeStep);
    if (name == "volumeDown") return volume(-kVolumeStep);
    if (name == "volumeMute") return mute();
    if (name == "brightnessUp") return brightness(kBrightnessStep);
    if (name == "brightnessDown") return brightness(-kBrightnessStep);

    if (name.starts_with("media")) {
        if (!services_.mpris) return unavailable("media control");
        const bool done = name == "mediaToggle" ? services_.mpris->playPause()
                          : name == "mediaNext" ? services_.mpris->next()
                                                : services_.mpris->previous();
        return done ? IpcReply{} : IpcReply::failure("no media player can do that");
    }

    if (!hypr || !hypr->ready()) return unavailable("Hyprland");
    if (name == "toggleActiveFloat") return window(hypr->toggleFloating());
    if (name == "cycleWindowWidth") return window(hypr->cycleWindowWidth());
    if (name == "parkActiveToBubble") return window(hypr->parkToBubble());
    if (name == "popLastBubble") return hypr->popLastBubble() ? IpcReply{} : IpcReply::failure("there is no bubble");
    if (name == "toggleShowDesktop") return window(hypr->toggleShowDesktop());
    if (name == "syncWindows") {
        hypr->update();
        return {};
    }
    return IpcReply::failure("unknown command: " + name);
}

std::string ShellCommands::status() const {
    using os_services::Json;
    Json out = Json::object();
    out.set("pid", int(getpid()));
    if (const auto *hypr = services_.hypr) {
        Json state = Json::object();
        state.set("connected", hypr->connected());
        state.set("workspace", hypr->focusedWorkspace());
        state.set("windows", int(hypr->windows().size()));
        state.set("bubbles", int(hypr->bubbleWindows().size()));
        const auto *active = hypr->activeWindow();
        state.set("activeWindow", active ? Json(active->address) : Json());
        out.set("hyprland", std::move(state));
    }
    if (const auto *system = services_.system) {
        out.set("theme", system->lightMode() ? "light" : "dark");
        const auto &audio = system->audio();
        out.set("volume", audio.available ? Json(int(std::lround(audio.volume * 100))) : Json());
        out.set("muted", audio.muted);
        const auto &backlight = system->brightness();
        out.set("brightness", backlight.available ? Json(int(std::lround(backlight.value * 100))) : Json());
    }
    if (hooks_.isPanelOpen) {
        static constexpr std::pair<PanelId, const char *> kPanels[] = {
            {PanelId::StartMenu, "startMenu"},     {PanelId::Launcher, "launcher"},
            {PanelId::ControlCenter, "controlCenter"}, {PanelId::QuickAgent, "quickAgent"},
            {PanelId::AgentHub, "agentHub"},       {PanelId::SessionMenu, "sessionMenu"},
            {PanelId::Overview, "overview"},       {PanelId::SpatialRing, "spatialRing"}};
        Json open = Json::array();
        for (const auto &[panel, label] : kPanels) {
            if (hooks_.isPanelOpen(panel)) open.push(label);
        }
        out.set("open", std::move(open));
    }
    return out.dump();
}

} // namespace os_shell::core
