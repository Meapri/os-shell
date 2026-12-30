#pragma once

#include "os_shell/shell_context.hpp"

#include <memory>

namespace os_shell {

// Win+A: the notification inbox and the quick controls, two glass cards in one surface.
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

    // For placement and tests; null after shutdown().
    uiui::LinuxHost *host() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace os_shell
