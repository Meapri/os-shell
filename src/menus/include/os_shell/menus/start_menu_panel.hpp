#pragma once

#include "os_shell/shell_context.hpp"

#include <memory>

namespace os_shell {

// Win: one sheet of glass, 620 points wide, 8 above the bar. The pinned apps and what the agent is doing, or all apps; at
// the foot a field and three buttons. What is typed turns the page into the best apps and the agent, with what the
// selected app can do below them.
//
// Return opens the selected app and Shift+Return hands the query to the agent. A right click opens an app as a floating
// mini-window. Tab goes to all apps and back.
class StartMenuPanel final : public PanelInterface {
public:
    // Created hidden. `context` and what it points to must outlive the panel.
    explicit StartMenuPanel(ShellContext &context);
    ~StartMenuPanel() override;

    void open(bool allApps = false);
    // "All apps" scrolls an open menu there; otherwise an open menu closes.
    void toggle(bool allApps);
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
