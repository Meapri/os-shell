#pragma once

#include "os_shell/shell_context.hpp"

#include <memory>

namespace os_shell {

// The toasts of NotificationService. The panel shows and hides itself: it is on screen only while there are
// toasts, and takes the pointer only where they are.
class NotificationsPanel final : public PanelInterface {
public:
    // Created hidden. `context` and what it points to must outlive the panel.
    explicit NotificationsPanel(ShellContext &context);
    ~NotificationsPanel() override;

    // Moves the toasts away from the right edge, for example beside an open control center.
    void setRightInset(int points);

    void setAppearance(bool lightMode) override;
    // False keeps toasts off the screen (a lock screen, a full-screen video) until set back. True at first.
    void setVisible(bool visible) override;
    // Whether a toast is on screen.
    bool isVisible() const override;
    // Drops the surface and every subscription.
    void shutdown() override;

    // For placement and tests; null after shutdown().
    uiui::LinuxHost *host() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace os_shell
