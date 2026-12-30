// The glass menu of the tray and of the app tiles. Private to the library.
#pragma once

#include "ui.hpp"

namespace os_shell::bar {

class MenuPopup {
    public:
    explicit MenuPopup(ShellContext &context);

    struct Request {
        std::string owner; // whatever opened it, to tell one menu from another
        std::string output;
        BarEdge edge = BarEdge::Bottom;
        RectD anchor; // on the output
        os_services::MenuItem root;
        std::function<void(int id)> onPick;
        std::function<void(int id)> onLevel; // a submenu opened
        std::function<void()> onClosed;
    };
    void open(Request request);
    // The app changed its menu while it is open
    void update(os_services::MenuItem root);
    // A submenu whose items the app only fills in when it opens
    void fill(int id, std::vector<os_services::MenuItem> children);
    void close();
    void closeNow();
    void setAppearance(uiui::UserInterfaceStyle style);
    bool isOpen() const { return overlay_.isOpen(); }
    const std::string &owner() const { return request_.owner; }

    // Icons by name, for items that bring no picture
    std::function<os_services::ImagePtr(const std::string &name, int size)> loadIcon;

    ui::Overlay &overlay() { return overlay_; }
    const std::vector<MenuRow> &rows() const { return rows_; }
    RectD cardFrame() const { return frame_; }

    private:
    void ensureBuilt();
    void clearContent();
    void rebuild();
    void pick(size_t index);
    void goBack();
    void select(int index);
    bool key(const uiui::wayland::KeyInput &event);
    void finish(int id);

    ShellContext &context_;
    ui::Later later_;
    ui::Overlay overlay_;
    bool built_ = false;
    std::shared_ptr<uiui::VisualEffectView> card_;
    std::shared_ptr<uiui::View> list_;
    std::vector<std::shared_ptr<ui::Pressable>> views_; // one per row, null for separators
    std::vector<std::shared_ptr<ui::IconView>> icons_;  // cleared on close so every menu icon frees at once
    Request request_;
    std::vector<MenuRow> rows_;
    std::vector<int> path_;
    RectD frame_;
    int selected_ = -1;
};

} // namespace os_shell::bar
