// The menu of something on the bar or under the pointer, on glass of its own.
#pragma once

#include "ui.hpp"

#include "UiUi/Views/ScrollView/ScrollView.h"

#include <map>
#include <optional>

namespace os_shell::bar {

class MenuPopup {
    public:
    explicit MenuPopup(ShellContext &context);

    struct Request {
        std::string owner;
        std::string output;
        BarEdge edge = BarEdge::Bottom;
        RectD anchor;
        std::optional<PointD> at; // opens from this point instead of beside the bar
        os_services::MenuItem root;
        std::map<int, std::string> symbols;
        std::function<void(int)> onPick;
        std::function<void(int)> onLevel;
        std::function<void()> onClosed;
    };
    void open(Request request);
    // False when that is what it shows already
    bool update(os_services::MenuItem root);
    void fill(int id, std::vector<os_services::MenuItem> children);
    void close(std::function<void()> after = {});
    void closeNow();
    void setAppearance(uiui::UserInterfaceStyle style) { overlay_.setAppearance(style); }
    bool isOpen() const { return overlay_.isOpen(); }
    const std::string &owner() const { return request_.owner; }
    ui::Overlay &overlay() { return overlay_; }
    const std::vector<MenuRow> &rows() const { return rows_; }
    RectD cardFrame() const { return frame_; }

    private:
    void build();
    void clearContent();
    void rebuild(bool preserve = false);
    void refresh();
    void pick(size_t index);
    void goBack();
    void select(int index, bool keyboard = false);
    bool key(const uiui::wayland::KeyInput &event);
    void notifyClosed();
    std::shared_ptr<const uiui::Image> rowIcon(const MenuRow &row) const;

    ShellContext &context_;
    ui::Later later_;
    ui::Overlay overlay_;
    std::shared_ptr<uiui::View> holder_, content_;
    std::shared_ptr<uiui::VisualEffectView> card_;
    std::shared_ptr<uiui::ScrollView> list_;
    Request request_;
    std::vector<MenuRow> rows_;
    std::vector<RectD> boxes_;
    std::vector<std::shared_ptr<ui::ActionButton>> buttons_;
    std::vector<int> path_;
    RectD frame_;
    int selected_ = -1;
    bool stale_ = false; // what it shows is older than request_.root
    uint64_t revision_ = 0;
};

} // namespace os_shell::bar
