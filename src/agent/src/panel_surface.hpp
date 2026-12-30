#pragma once

#include "agent_logic.hpp"
#include "os_services/paths.hpp"
#include "os_shell/shell_context.hpp"
#include "widgets.hpp"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"

namespace os_shell::agent {

// Both panels are one sheet of glass with this lifetime. Closed it holds no swapchain and no subscriptions,
// and one that has never opened owns no views.
class PanelSurface {
    public:
    virtual ~PanelSurface();
    void hide();
    void shutdown();
    void setAppearance(bool light);
    bool visible() const { return visible_; }
    bool onScreen() const { return host_ && host_->surface().isMapped(); }
    uint64_t presents() const;

    // How the sheet looks and comes in. Its content starts `travel` points off and the glass itself stays put.
    struct Style {
        double radius = 32;
        double fieldSize = 18;
        double enter = .16, leave = .11;
        double travel = -6;
    };

    protected:
    PanelSurface(ShellContext &context, Style style);
    virtual void build() = 0;
    virtual void refresh() = 0;
    virtual void opened() {}
    virtual void closing() {}
    virtual bool key(const uiui::wayland::KeyInput &) { return false; }
    virtual void submit() = 0;

    bool prepare(uiui::wayland::LayerConfig config);
    void show();
    void update();
    void transfer(Action openOther);
    void resizeSheet(double height, bool animate = false);
    void setDraft(const std::string &text);
    // Places the field, its hint and the send button in an editor row of `parent`.
    void placeEditor(const ViewPtr &parent, ipr::Rect frame);
    void setHint(const std::string &text);
    // The output's size in points.
    uiui::wayland::Size outputSize() const;
    void ask(os_services::AgentAsk question);
    void cancelTask();
    void copyAnswer();
    void notify(std::string message);
    void clearNotice();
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
    std::shared_ptr<uiui::ActivityIndicatorView> spinner;
    ButtonPtr send;
    TextPtr hint;
    double width = 0;
    double maxHeight = 0;

    private:
    void suspend();
    void draftChanged();
    void updateSend();
    void finishHide();
    bool handleKey(const uiui::wayland::KeyInput &event);
    void copyText(std::string_view text);
    void paste();

    std::shared_ptr<int> life_ = std::make_shared<int>(0);
    std::unique_ptr<uiui::LinuxHost> host_;
    std::shared_ptr<uiui::VisualEffectView> glass_;
    Style style_;
    std::string sendState_;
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
