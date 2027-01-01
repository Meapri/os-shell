#pragma once

#include "agent_logic.hpp"
#include "os_services/paths.hpp"
#include "os_shell/shell_context.hpp"
#include "widgets.hpp"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"

namespace os_shell::agent {

// Both panels are one sheet of Regular glass that stands on the bar, with this lifetime. Closed it holds no
// swapchain and no subscriptions, and one that has never opened owns no views.
class PanelSurface {
    public:
    virtual ~PanelSurface();
    void hide();
    void shutdown();
    void setAppearance(bool light);
    bool visible() const { return visible_; }
    bool onScreen() const { return host_ && host_->surface().isMapped(); }
    uint64_t presents() const;

    static constexpr int kEdge = 8;        // to the edges of the screen, and to the bar
    static constexpr int kAboveBar = 56;   // the bar with that space above and below it
    static constexpr double kRadius = 26;

    protected:
    explicit PanelSurface(ShellContext &context);
    virtual void build() = 0;
    virtual void refresh() = 0;
    virtual void opened() {}
    virtual void closing() {}
    virtual void teardown() {}
    virtual bool key(const uiui::wayland::KeyInput &) { return false; }
    virtual void submit() = 0;

    // `config` places the sheet's glass; `left` its left edge, without one it is centered.
    bool prepare(uiui::wayland::LayerConfig config, std::optional<int> left = {});
    void show();
    void update();
    void transfer(Action openOther);
    // Grows from the bar upward.
    void resizeSheet(double height, bool animate = false);
    void setDraft(const std::string &text);
    // The field and the send button at the foot of the sheet, from `x` on.
    void placeComposer(double x, double y, double width);
    void setHint(const std::string &text);
    // The output's size in points.
    uiui::wayland::Size outputSize() const;
    void ask(os_services::AgentAsk question);
    void cancelTask();
    void copyAnswer();
    void notify(std::string message);
    void clearNotice();
    // The answer was just copied: its button says so.
    bool copied() const;
    // The line above the composer, shown only while something is wrong. Returns the height it takes.
    double placeNotice(const std::string &message, double x, double bottom, double width);
    void loadAnswer();
    const os_services::AgentTask *task() const;
    bool online() const { return service && service->online(); }

    // Keep signal subscriptions scoped to visibility. An in-flight notification
    // takes its own copy of the handler, hence the lifetime check as well.
    template <typename... Ts, class F> void observe(os_services::Signal<Ts...> &signal, F handler) {
        auto id = signal.connect([this, life = lifetime(), handler](Ts... args) {
            if (!life.expired() && visible_) handler(args...);
        });
        disconnect_.push_back([&signal, id] { signal.disconnect(id); });
    }
    std::weak_ptr<int> lifetime() const { return life_; }

    ShellContext &ctx;
    os_services::AgentService *service;
    std::string taskId;
    std::string notice;
    bool asking = false;
    std::shared_ptr<uiui::ViewController> root;
    ViewPtr sheet;
    std::shared_ptr<uiui::LinuxTextField> field;
    SpinnerPtr spinner;
    ButtonPtr send;
    double width = 0;
    double maxHeight = 0;

    private:
    void suspend();
    void finishHide();
    bool handleKey(const uiui::wayland::KeyInput &event);
    void copyText(std::string_view text);
    void paste();

    std::shared_ptr<int> life_ = std::make_shared<int>(0);
    std::unique_ptr<uiui::LinuxHost> host_;
    std::shared_ptr<uiui::VisualEffectView> glass_;
    LabelPtr noticeText_;
    IconPtr noticeIcon_;
    bool sendStops_ = false;
    bool light_;
    bool visible_ = false;
    uint64_t frames_ = 0;
    std::string loading_;
    std::vector<Action> disconnect_;
    std::unique_ptr<uiui::wayland::Timer> closeTimer_, noticeTimer_;
    uiui::ViewAnimation fade_, resize_, travel_;
    struct Clipboard;
    std::unique_ptr<Clipboard> clipboard_;
};

} // namespace os_shell::agent
