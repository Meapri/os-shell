#pragma once

#include "os_shell/shell_context.hpp"

#include <memory>

namespace os_shell {

// Win: search, pinned apps, every app by category, recent apps and agent tasks.
//
// While searching, Return opens the selected row and Shift+Return hands the query to the agent. A right
// click opens an app as a floating mini-window.
class StartMenuPanel final : public PanelInterface {
public:
    // Created hidden. `context` and what it points to must outlive the panel.
    explicit StartMenuPanel(ShellContext &context);
    ~StartMenuPanel() override;

    void open(bool allApps = false);
    // "All apps" switches an open menu; otherwise an open menu closes.
    void toggle(bool allApps);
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
