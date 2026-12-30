// A glass sheet on its own layer surface, with the opening and closing both agent panels share.
//
// The surface has a fixed size; only the sheet on it changes its height, and the rest neither shows nor takes
// clicks. Closed, there is no swapchain, no keyboard and no wakeup.
#pragma once

#include "os_shell/shell_context.hpp"

#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "UiUiLinux/EventLoop.h"
#include "UiUiLinux/LinuxTextField.h"
#include "os_services/process.hpp"

#include <functional>
#include <memory>
#include <string>

namespace os_shell::agent {

// A text field whose placeholder is readable over glass; the system's placeholder color is not.
std::shared_ptr<uiui::LinuxTextField> makePromptField();

class PanelSurface {
    public:
    static constexpr double kCornerRadius = 24;

    PanelSurface(ShellContext &context, uiui::wayland::LayerConfig config);
    ~PanelSurface();
    PanelSurface(const PanelSurface &) = delete;
    PanelSurface &operator=(const PanelSurface &) = delete;

    // Builds the panel's views into content(); runs once, before the first opening.
    std::function<void()> build;
    // Escape, before anything else sees it.
    std::function<void()> onEscape;
    // Every other key press. Returning true consumes it.
    std::function<bool(const uiui::wayland::KeyInput &)> onKey;
    // The surface is gone from the screen; `closed` says it was not told to.
    std::function<void()> onHidden;

    void open();
    // Gives the keyboard back at once and fades out; or is gone at once.
    void close(bool animated = true);

    // Between open and close.
    bool isOpen() const {
        return open_;
    }

    // Also while fading out.
    bool isOnScreen() const;

    bool isBuilt() const {
        return host_ != nullptr;
    }

    void setAppearance(bool light);

    // Where the panel's views go, clipped to the sheet.
    const std::shared_ptr<uiui::View> &content() const {
        return content_;
    }

    void setSheetHeight(double height, bool animated);
    double sheetHeight() const {
        return sheetHeight_;
    }

    uiui::LinuxHost *host() const {
        return host_.get();
    }

    // Ends the input method's syllable for good, so it does not turn up in what is typed next.
    void resetComposition(uiui::LinuxTextField &field);

    void copy(const std::string &text);
    void pasteInto(const std::shared_ptr<uiui::LinuxTextField> &field);

    private:
    struct ClipboardRunner;

    void create();
    void finishClosing();
    void fadeIn();
    void applyInputRegion();
    ClipboardRunner &ensureClipboard();

    ShellContext &context_;
    uiui::wayland::LayerConfig config_;
    std::unique_ptr<uiui::LinuxHost> host_;
    std::shared_ptr<uiui::View> sheet_;
    std::shared_ptr<uiui::VisualEffectView> glass_;
    std::shared_ptr<uiui::View> content_;
    bool light_;
    bool open_ = false;
    double sheetHeight_;
    // Decides when the fade is over: frames stop coming when the display sleeps.
    std::unique_ptr<uiui::wayland::Timer> closing_;
    std::unique_ptr<uiui::wayland::Timer> opening_;
    uint64_t presentsBefore_ = 0;
    int waits_ = 0;

    std::unique_ptr<ClipboardRunner> clipboard_;
};

} // namespace os_shell::agent
