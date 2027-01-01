// The taskbar: cards of glass docked to any edge of the screen, its reveal sensor and its menus.
#pragma once

#include "os_shell/bar/bar_model.hpp"
#include "os_shell/shell_context.hpp"

#include <chrono>
#include <memory>
#include <string>

namespace os_shell::bar {

// Shows itself from construction and follows SystemControlService::barPrefs() from then on. With auto-hide
// it leaves while the workspace has windows, and a four-pixel sensor at the edge brings it back.
//
// The context must outlive the panel. Its services may be null and its actions empty; `actions` is read
// when something is clicked, so it can be filled in later.
class TaskbarPanel final : public PanelInterface {
    public:
    // `output` is a connector such as "eDP-1"; empty takes the first one
    explicit TaskbarPanel(ShellContext &context, std::string output = {});
    ~TaskbarPanel() override;

    void setAppearance(bool lightMode) override;
    // Off removes the bar and its sensor altogether. On at first.
    void setVisible(bool visible) override;
    // The bar is on the screen, or on its way
    bool isVisible() const override;
    void shutdown() override;

    // After outputs came or went: call it from WaylandApp::setOutputsChangedHandler.
    void syncOutputs();

    // Other panels tell the bar when they open and close: it stays up meanwhile and lights their button.
    void setPanelOpen(PanelId panel, bool open);
    // Reveals the bar for a moment
    void peek(std::chrono::milliseconds duration = std::chrono::milliseconds(2000));
    // The way from the lock screen to the desktop. `prepare` shows the bar with nothing on it yet, while the lock
    // still covers it; `play` has it grow into place out of the middle of the screen.
    void prepareUnlockReveal();
    void playUnlockReveal();
    // Into the lock screen: into the middle of the screen, with the windows
    void playLockConceal();

    void openTrayMenu(const std::string &key);
    void closeMenus();
    bool isMenuOpen() const;

    const BarGeometry &geometry() const;
    // On the output, in points
    RectD barFrame() const;

    // The surfaces, for diagnostics and tests
    uiui::LinuxHost &barHost() const;
    uiui::LinuxHost &sensorHost() const;
    uiui::LinuxHost &menuHost() const;
    uiui::LinuxHost *sensorHostIfCreated() const;
    uiui::LinuxHost *menuHostIfCreated() const;
    uint64_t menuRetiredFrames() const;
    uiui::LinuxHost *previewHostIfCreated() const;
    uint64_t previewRetiredFrames() const;

    private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace os_shell::bar
