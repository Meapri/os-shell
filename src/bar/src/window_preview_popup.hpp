// Windows Aero Peek style taskbar window thumbnail preview popup.
// Non-focus-stealing Layer::Top clear glass card showing live-captured window thumbnails for a hovered running app.
//
// One layer surface spans the bar's side of the output for as long as it is open. The glass moves and grows within it, and
// the cards of each app lie on a page of their own that fades into the next one. Nothing of that configures the surface.
#pragma once

#include "os_shell/bar/bar_model.hpp"
#include "ui.hpp"

#include "UiUi/Views/ScrollView/ScrollView.h"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace os_shell::bar {

class WindowPreviewPopup final {
    public:
    struct Request {
        std::string appKey;
        std::string output;
        BarEdge edge = BarEdge::Bottom;
        RectD anchor;
        std::vector<std::string> windows; // HyprWindow addresses in app order
        std::function<void(bool)> onPointerInside;
        std::function<void(const std::string &address)> onFocus;
        std::function<void(const std::string &address)> onCloseWindow;
        std::function<void(const std::string &address)> onPeek;
        std::function<void(bool commit)> onEndPeek;
        std::function<void()> onClosed;
    };

    explicit WindowPreviewPopup(ShellContext &context);
    ~WindowPreviewPopup();

    // Opens it, takes it over to another app, or brings what it shows up to date. One that fades out comes back from there.
    void show(Request request);
    // Takes the pictures of an app the pointer stays on, so that they are there when its turn comes
    void lookAhead(const std::vector<std::string> &windows, const std::string &output);
    void forget(); // it went on before that
    void close(std::function<void()> after = {});
    void closeNow();

    bool isOpen() const { return open_; }
    bool isFadingOut() const { return host_ && !open_ && !after_; }
    bool isPointerInside() const { return pointerInside_; } // or in the gap between it and the bar
    const std::string &appKey() const { return request_.appKey; }
    RectD frame() const; // of the glass on the output, where it is or is going to

    void setAppearance(uiui::UserInterfaceStyle style);
    uiui::LinuxHost *hostIfCreated() const { return host_.get(); }
    uint64_t retiredFrames() const { return retiredFrames_; }

    private:
    using Clock = std::chrono::steady_clock;
    struct Card;
    struct Page;
    struct Capture {
        std::shared_ptr<const uiui::Image> image;
        Clock::time_point taken;
    };

    bool isVisible() const { return host_ && (open_ || hideTimer_.isActive()); }
    void ensureHost(const uiui::wayland::LayerConfig &config);
    void enterWhenSeen();
    void enter();
    void turnTo(const std::string &appKey, bool animated);
    void fill(const std::vector<const os_services::HyprWindow *> &windows, bool animated);
    void arrange(bool animated);
    void dropLeaving();
    std::shared_ptr<Card> makeCard(const os_services::HyprWindow &window);
    void askToClose(const std::shared_ptr<Card> &card);
    void forgetAsked();
    void cardHoverChanged(const std::shared_ptr<Card> &card, bool inside);
    void applyPeek();
    void stopPeek(bool commit);
    void wantCaptures(const std::vector<const os_services::HyprWindow *> &windows, bool again);
    void pumpCaptures();
    void capture(const std::string &stableId);
    void captured(uint64_t life, const std::string &stableId, const os_services::ImagePtr &pixels);
    void updateInput();
    void finishHide();
    void retireHost();
    void clearContent();
    void notifyClosed();

    ShellContext &context_;
    ui::Later later_;
    Request request_;
    PreviewLayout layout_;
    std::optional<RectD> left_; // what the glass had when a window of it closed, as long as the pointer is still there
    std::optional<uiui::UserInterfaceStyle> appearance_;
    std::shared_ptr<ui::RootView> root_;
    std::shared_ptr<uiui::View> holder_; // fades, and comes from the bar with the glass
    std::shared_ptr<uiui::VisualEffectView> glass_;
    std::shared_ptr<uiui::View> content_; // as large as the glass, and clips the pages to it
    std::unique_ptr<uiui::LinuxHost> host_;
    std::vector<std::unique_ptr<uiui::LinuxHost>> retired_;
    std::shared_ptr<Page> page_;
    std::vector<std::shared_ptr<Page>> leaving_;        // on their way out, the latest last
    std::vector<std::shared_ptr<uiui::View>> gone_;     // cards of closed windows, likewise

    // The pictures of every app seen while it is open, and none of them afterwards
    std::map<std::string, Capture> captures_;
    std::vector<std::string> wanted_, queue_;
    std::set<std::string> inFlight_;
    std::map<std::string, int> failures_;

    bool open_ = false;
    bool looking_ = false; // ahead, and not open yet
    bool pointerInside_ = false;
    bool pendingEnter_ = false;
    bool peeking_ = false;
    std::string pendingPeek_;
    double scale_ = 1.0;
    uint64_t life_ = 0; // counts how often it was done with, for what arrives late about an earlier one
    uint64_t framesBefore_ = 0;
    int enterLooks_ = 0;
    uint64_t retiredFrames_ = 0;
    Clock::time_point shrankAt_{};

    std::function<void()> after_;
    uiui::wayland::Timer hideTimer_, enterTimer_, afterTimer_, leaveTimer_, askedTimer_, peekTimer_;
};

} // namespace os_shell::bar
