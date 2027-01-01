// The windows of all workspaces at a glance (Win+Tab).
#pragma once

#include "os_shell/bar/bar_model.hpp"
#include "os_shell/shell_context.hpp"

#include <functional>
#include <memory>
#include <string>

namespace os_shell::bar {

// Keys: arrows and Enter pick a window, Delete closes it, Shift+1–5 moves it, 1–5 switch workspace, Tab
// changes between all workspaces and the current one, Escape closes. Previews are single pictures taken
// when it opens; closed, the panel holds neither them nor a swapchain.
class OverviewPanel final : public PanelInterface {
    public:
    explicit OverviewPanel(ShellContext &context);
    ~OverviewPanel() override;

    // On the focused output. Asked again for what it already shows, it closes.
    void open(bool allWorkspaces);
    void close();
    bool isOpen() const;
    std::function<void(bool open)> onOpenChanged;

    void setAppearance(bool lightMode) override;
    void setVisible(bool visible) override;
    bool isVisible() const override { return isOpen(); }
    void shutdown() override;

    // Of the card of a window, on the output; nothing while it has none
    std::optional<RectD> cardFrame(const std::string &address) const;
    std::string selectedWindow() const;
    size_t cardCount() const;
    uiui::LinuxHost &host() const;
    uiui::LinuxHost *hostIfCreated() const;
    uint64_t retiredFrames() const;

    private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace os_shell::bar
