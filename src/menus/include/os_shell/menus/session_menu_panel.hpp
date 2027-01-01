#pragma once

#include "os_shell/shell_context.hpp"

#include <memory>

namespace os_shell {

// Win+Alt+C: lock, sleep, log out, restart and power off. The last three end what is open and ask first: the button that
// was pressed becomes the filled one and wants a second press. L, S, O, R and P or 1 to 5 choose from the keyboard.
class SessionMenuPanel final : public PanelInterface {
public:
    // Created hidden. `context` and what it points to must outlive the panel.
    explicit SessionMenuPanel(ShellContext &context);
    ~SessionMenuPanel() override;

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
