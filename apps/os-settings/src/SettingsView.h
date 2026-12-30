#pragma once

#include "Model.h"
#include "Pages.h"
#include "UiUi/Views/ScrollView/ScrollView.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "Widgets.h"
#include <array>
#include <functional>
#include <memory>

// The window's content: sections on the left, the page of the chosen one on the right.
class SettingsView final : public uiui::View {
    public:
    struct Actions {
        std::function<void()> close;
        std::function<void()> move; // the window follows the pointer from here on
    };

    static std::shared_ptr<SettingsView> create(Model &model, Section section, Actions actions);

    Section section() const { return section_; }
    void show(Section section);
    // Something in the model changed
    void refresh();
    void scrollBy(double points);
    // Everything that can be clicked, in window coordinates
    std::vector<Row::Target> targets();

    protected:
    void layoutSubviews() override;

    private:
    class SidebarItem;
    class DragArea;
    class ScrollObserver;

    void updateScrollEdge();

    Model *model_ = nullptr;
    Section section_ = Section::Appearance;
    std::shared_ptr<uiui::VisualEffectView> sidebar_;
    std::shared_ptr<uiui::Label> name_, title_, subtitle_, hint_;
    std::array<std::shared_ptr<SidebarItem>, kSections.size()> items_;
    std::shared_ptr<DragArea> dragArea_, sidebarDragArea_;
    std::shared_ptr<uiui::Button> close_;
    std::shared_ptr<HoverTracker> closeHover_;
    std::shared_ptr<uiui::View> edge_;
    std::shared_ptr<uiui::ScrollView> scroll_;
    std::shared_ptr<ScrollObserver> observer_;
    std::shared_ptr<Page> page_;
};
