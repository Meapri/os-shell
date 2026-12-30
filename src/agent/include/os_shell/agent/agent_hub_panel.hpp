// The agent hub (Win+Shift+K): every task with its answer and tool log, and a live picture of the Agent
// Spaces (workspaces 90-99) agents work on.
#pragma once

#include "os_shell/shell_context.hpp"

#include <memory>
#include <string>
#include <vector>

namespace os_shell {

// `context` and its services must outlive the panel. Until it is first opened the panel has no surface, and
// closed it has no swapchain, captures nothing and causes no wakeup.
class AgentHubPanel final : public PanelInterface {
    public:
    explicit AgentHubPanel(ShellContext &context);
    ~AgentHubPanel() override;

    // Opens the hub with this task selected, or the one selected last, or the newest.
    void openTask(const std::string &focusTaskId = {});
    // Stops the preview at once, fades out, then frees the surface.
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
        std::string taskId, answer, text, preedit;
        std::vector<int> spaces;
        // The space being captured, 0 for none, and how many of its frames have been shown.
        int previewSpace = 0;
        uint64_t previewFrames = 0;
        size_t rows = 0;
        uint64_t presents = 0;
    };
    Snapshot snapshot() const;

    private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace os_shell
