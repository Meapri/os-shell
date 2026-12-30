// Frozen architectural interface shared across Wave 3 os-shell panel libraries.
// Every panel library (core, bar, menus, agent) builds and tests independently against this header.
#pragma once

#include "UiUi/Colors/Color.h"
#include "UiUi/Images/Image.h"
#include "UiUiLinux/IprVulkanSurfaceBackend.h"
#include "UiUiLinux/UiUiLinuxHost.h"
#include "UiUiLinux/WaylandApp.h"
#include "os_services/os_services.hpp"

#include <functional>
#include <memory>
#include <string>

namespace os_shell {

enum class PanelId {
    StartMenu,
    Launcher,
    ControlCenter,
    QuickAgent,
    AgentHub,
    SessionMenu,
    Overview,
    SpatialRing,
};

// Pure colorless iOS 26 / macOS Tahoe neutral palette for high-contrast UI on crystal glass.
// Never uses arbitrary Material You purple/lavender tints.
struct ShellPalette {
    static uiui::Color inkPrimary(bool light) {
        return light ? uiui::Color(0x09 / 255.0f, 0x09 / 255.0f, 0x0b / 255.0f, 1.0f)
                     : uiui::Color(0xfa / 255.0f, 0xfa / 255.0f, 0xfa / 255.0f, 1.0f);
    }
    static uiui::Color inkSecondary(bool light) {
        return light ? uiui::Color(0x27 / 255.0f, 0x27 / 255.0f, 0x2a / 255.0f, 1.0f)
                     : uiui::Color(0xe4 / 255.0f, 0xe4 / 255.0f, 0xe7 / 255.0f, 1.0f);
    }
    static uiui::Color inkMuted(bool light) {
        return light ? uiui::Color(0x52 / 255.0f, 0x52 / 255.0f, 0x5b / 255.0f, 1.0f)
                     : uiui::Color(0xa1 / 255.0f, 0xa1 / 255.0f, 0xaa / 255.0f, 1.0f);
    }
    static uiui::Color surfaceSubtle(bool light) {
        return light ? uiui::Color(0.0f, 0.0f, 0.0f, 0.055f)
                     : uiui::Color(1.0f, 1.0f, 1.0f, 0.085f);
    }
    static uiui::Color surfaceHover(bool light) {
        return light ? uiui::Color(0.0f, 0.0f, 0.0f, 0.095f)
                     : uiui::Color(1.0f, 1.0f, 1.0f, 0.145f);
    }
    static uiui::Color hairline(bool light) {
        return light ? uiui::Color(0.0f, 0.0f, 0.0f, 0.10f)
                     : uiui::Color(1.0f, 1.0f, 1.0f, 0.14f);
    }
    static uiui::Color accent(bool light) {
        return light ? uiui::Color(0.0f, 0.478f, 1.0f, 1.0f)
                     : uiui::Color(0.039f, 0.518f, 1.0f, 1.0f);
    }
    static uiui::Color green(bool light) {
        return light ? uiui::Color(0.157f, 0.722f, 0.314f, 1.0f)
                     : uiui::Color(0.188f, 0.820f, 0.345f, 1.0f);
    }
    static uiui::Color amber(bool light) {
        return light ? uiui::Color(0.851f, 0.467f, 0.024f, 1.0f)
                     : uiui::Color(1.0f, 0.624f, 0.039f, 1.0f);
    }
    static uiui::Color red(bool light) {
        return light ? uiui::Color(0.863f, 0.149f, 0.149f, 1.0f)
                     : uiui::Color(1.0f, 0.271f, 0.227f, 1.0f);
    }
};

struct ShellServices {
    os_services::HyprlandService *hypr = nullptr;
    os_services::ToplevelService *toplevel = nullptr;
    os_services::DesktopAppsService *apps = nullptr;
    os_services::SniTrayService *tray = nullptr;
    os_services::NotificationService *notifications = nullptr;
    os_services::MprisService *mpris = nullptr;
    os_services::SystemControlService *system = nullptr;
    os_services::AgentService *agent = nullptr;
    os_services::ScreencopyService *screencopy = nullptr;
};

struct ShellActions {
    std::function<void(PanelId)> togglePanel;
    std::function<void(PanelId)> closeAllExcept;
    std::function<void()> closeAllPopups;
    std::function<void()> openSettings;
    std::function<void(bool allApps)> openStartMenu;
    std::function<void(const std::string &initialPrompt)> openQuickAgent;
    std::function<void(const std::string &focusTaskId)> openAgentHub;
    std::function<void(bool allWorkspaces)> openOverview;
    std::function<void(int x, int y)> openSpatialRing;
    std::function<void(const std::string &symbol, const std::string &label, double value, bool muted)> showOsd;
    std::function<void(const std::string &zone)> setSnapPreview;
};

struct ShellContext {
    uiui::wayland::WaylandApp &app;
    std::shared_ptr<ipr::vulkan::Device> device;
    ShellServices services;
    ShellActions actions;

    bool isLight() const {
        return services.system ? services.system->lightMode() : true;
    }

    uiui::UserInterfaceStyle uiStyle() const {
        return isLight() ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark;
    }

    std::unique_ptr<uiui::wayland::IprVulkanSurfaceBackend> makeBackend() const {
        return std::make_unique<uiui::wayland::IprVulkanSurfaceBackend>(device);
    }
};

class PanelInterface {
public:
    virtual ~PanelInterface() = default;
    virtual void setAppearance(bool lightMode) = 0;
    virtual void setVisible(bool visible) { (void)visible; }
    virtual bool isVisible() const { return false; }
    virtual void shutdown() = 0;
};

} // namespace os_shell
