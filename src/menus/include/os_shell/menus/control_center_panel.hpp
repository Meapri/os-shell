#pragma once

#include "os_shell/shell_context.hpp"

#include <memory>

namespace os_shell {

// Win+A: one sheet of glass, 312 points wide, 8 above the bar and 8 from the end of the screen. The battery, what connects,
// light and sound, how fast the machine runs, and what plays. The lines for Wi-Fi, Bluetooth and notifications open as
// pages of the same sheet, and so do the sound outputs from the speaker beside the volume. The sun beside the brightness
// turns the theme. Escape goes back, and then closes.
class ControlCenterPanel final : public PanelInterface {
public:
    // Created hidden. `context` and what it points to must outlive the panel.
    explicit ControlCenterPanel(ShellContext &context);
    ~ControlCenterPanel() override;

    void open();
    void close();
    void toggle();

    void setAppearance(bool lightMode) override;
    void setVisible(bool visible) override;
    // False as soon as the panel starts to fade out.
    bool isVisible() const override;
    // Drops the surface and every subscription. The panel cannot be opened again.
    void shutdown() override;

    // For placement and tests; null while closed or after shutdown().
    uiui::LinuxHost *host() const;
    uint64_t retiredFrames() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace os_shell
