#pragma once

#include "os_shell/shell_context.hpp"

#include <memory>

namespace os_shell {

// Win+Space: one field for arithmetic, open windows, apps and the agent. Before anything is typed it holds the windows
// used last, so Return goes back to the previous one. The card is as tall as what is on it.
class LauncherPanel final : public PanelInterface {
public:
    // Created hidden. `context` and what it points to must outlive the panel.
    explicit LauncherPanel(ShellContext &context);
    ~LauncherPanel() override;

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
