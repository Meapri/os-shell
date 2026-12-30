#pragma once

#include "agent_logic.hpp"
#include "widgets.hpp"
#include "UiUi/Menus/Menu/Menu.h"
#include "UiUi/Views/CollectionView/CollectionView.h"
#include "UiUi/Views/CollectionViewDiffableDataSource/CollectionViewDiffableDataSource.h"

#include <map>

namespace os_shell::agent {

// Every task, newest first, by the id it keeps. Rows hold what a line shows and never an answer.
class TaskRail final : public uiui::CollectionViewDelegate, public std::enable_shared_from_this<TaskRail> {
    public:
    struct Actions {
        std::function<void(const std::string &)> select;
        // What a secondary click on a task offers.
        std::function<std::shared_ptr<uiui::Menu>(const std::string &)> menu;
    };
    static constexpr double kRowHeight = 64;

    static std::shared_ptr<TaskRail> create(double width, Actions actions);
    void present(const std::vector<os_services::AgentTask> &tasks, const std::string &selection);
    const std::shared_ptr<uiui::CollectionView> &view() const { return list_; }

    private:
    struct Item {
        std::string title, status, detail;
        bool operator==(const Item &) const = default;
    };
    class Cell;
    using Source = uiui::CollectionViewDiffableDataSource<int, std::string>;

    void didSelectItemAtIndexPath(uiui::CollectionView &, const uiui::IndexPath &) override;
    bool implementsContextMenuConfiguration() const override { return true; }
    std::shared_ptr<uiui::ContextMenuConfiguration> contextMenuConfigurationForItemsAtIndexPaths(
        uiui::CollectionView &, const std::vector<uiui::IndexPath> &, ipr::Point) override;

    std::shared_ptr<uiui::CollectionView> list_;
    std::shared_ptr<Source> source_;
    std::vector<std::string> order_;
    std::map<std::string, Item> items_;
    std::string selected_;
    Actions actions_;
};

} // namespace os_shell::agent
