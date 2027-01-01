// Windows Aero Peek style taskbar window thumbnail preview popup.
// Non-focus-stealing Layer::Top clear glass card showing live-captured window thumbnails for a hovered running app.
#pragma once

#include "os_shell/bar/bar_model.hpp"
#include "ui.hpp"

#include "UiUi/Views/ScrollView/ScrollView.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace os_shell::bar {

class WindowPreviewPopup final {
    public:
    struct Request {
        std::string appKey;
        std::string appId;
        std::string output;
        BarEdge edge = BarEdge::Bottom;
        RectD anchor;
        std::vector<std::string> windows; // HyprWindow addresses in app order
        std::function<void(bool)> onPointerInside;
        std::function<void(const std::string &address)> onFocus;
        std::function<void(const std::string &address)> onCloseWindow;
        std::function<void()> onClosed;
    };

    explicit WindowPreviewPopup(ShellContext &context);
    ~WindowPreviewPopup();

    void show(Request request);
    void refresh(); // live update when HyprlandService::changed fires while open
    void close(std::function<void()> after = {});
    void closeNow();

    bool isOpen() const { return open_; }
    bool isPointerInside() const { return pointerInside_; }
    const std::string &appKey() const { return request_.appKey; }

    void setAppearance(uiui::UserInterfaceStyle style);
    uiui::LinuxHost *hostIfCreated() const { return host_.get(); }
    uint64_t retiredFrames() const { return retiredFrames_; }

    private:
    struct Card;

    void ensureHost(const uiui::wayland::LayerConfig &config);
    void enterWhenSeen();
    void rebuild(bool animateIn);
    void layoutCards();
    void snapshot(Card &card);
    void pumpCaptures();
    void captured(uint64_t session, const std::string &stableId, const os_services::ImagePtr &pixels);
    void finishHide();
    void retireHost();
    void clearContent();
    void notifyClosed();

    ShellContext &context_;
    ui::Later later_;
    Request request_;
    std::optional<uiui::UserInterfaceStyle> appearance_;
    std::shared_ptr<ui::RootView> root_;
    std::shared_ptr<uiui::View> holder_, content_;
    std::shared_ptr<uiui::VisualEffectView> card_;
    std::shared_ptr<uiui::ScrollView> scroll_;
    std::unique_ptr<uiui::LinuxHost> host_;
    std::vector<std::unique_ptr<uiui::LinuxHost>> retired_;
    std::vector<std::shared_ptr<Card>> cards_;

    // Capture state (discarded on close so idle overhead is 0)
    std::map<std::string, std::shared_ptr<const uiui::Image>> captures_;
    std::vector<std::string> queue_;
    std::set<std::string> inFlight_;
    std::map<std::string, int> failures_;

    bool open_ = false;
    bool pointerInside_ = false;
    double scale_ = 1.0;
    double cardWidth_ = 212.0;
    SizeD surfaceSize_{};
    uint64_t session_ = 0;
    uint64_t framesBefore_ = 0;
    int enterLooks_ = 0;
    bool pendingEnter_ = false;
    uint64_t retiredFrames_ = 0;

    std::function<void()> after_;
    uiui::wayland::Timer hideTimer_, enterTimer_, afterTimer_;
};

} // namespace os_shell::bar
