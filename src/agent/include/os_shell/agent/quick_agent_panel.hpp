// The quick agent (Win+K): ask with the window, selection, clipboard or screen attached, and watch the answer
// stream in. Tasks outlive the panel; AgentHubPanel lists them all.
#pragma once

#include "os_shell/shell_context.hpp"

#include <memory>
#include <string>

namespace os_shell {

// `context` and its services must outlive the panel. Until it is first opened the panel has no surface, and
// closed it has no swapchain and causes no wakeup.
class QuickAgentPanel final : public PanelInterface {
    public:
    explicit QuickAgentPanel(ShellContext &context);
    ~QuickAgentPanel() override;

    // Opens the panel and takes the keyboard. A prompt is put into the field, not sent. A task that was still
    // running when the panel closed, or finished since, is shown again.
    void openWithPrompt(const std::string &initialPrompt = {});
    // Fades out, then frees the surface.
    void hide();

    void setAppearance(bool lightMode) override;
    void setVisible(bool visible) override;
    // False from the moment it starts to close.
    bool isVisible() const override;
    // Closes without a fade and leaves the services.
    void shutdown() override;

    // For tests and diagnostics.
    struct Snapshot {
        bool visible = false;
        bool onScreen = false;
        bool online = false;
        bool deep = false;
        bool expanded = false;
        std::string text, preedit, engine, taskId, answer, activity, notice;
        bool window = false, selection = false, clipboard = false, screenshot = false;
        uint64_t presents = 0;
    };
    Snapshot snapshot() const;

    private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace os_shell
