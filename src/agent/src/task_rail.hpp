#pragma once

#include "agent_logic.hpp"
#include "widgets.hpp"
#include "UiUi/Views/CollectionView/CollectionView.h"
#include "UiUi/Views/CollectionViewDiffableDataSource/CollectionViewDiffableDataSource.h"

#include <map>

namespace os_shell::agent {

// Every task, newest first, by the id it keeps. Rows hold what a line shows and never an answer.
class TaskRail final : public uiui::CollectionViewDelegate, public std::enable_shared_from_this<TaskRail> {
    public:
    using Select = std::function<void(const std::string &)>;
    static constexpr double kRow = 46;

    static std::shared_ptr<TaskRail> create(double width, Select select);
    // Signs of tasks that run turn only while the list is `live`.
    void present(const std::vector<os_services::AgentTask> &tasks, const std::string &selection, bool live);
    // Stops what moves in it.
    void rest();
    ViewPtr view() const { return fade_; }
    void setFrame(ipr::Rect frame);
    void scrollViewDidScroll(uiui::ScrollView &) override { fade_->update(); }

    private:
    struct Item {
        std::string title, status, detail;
        bool operator==(const Item &) const = default;
    };
    class Cell;
    using Source = uiui::CollectionViewDiffableDataSource<int, std::string>;

    void didSelectItemAtIndexPath(uiui::CollectionView &, const uiui::IndexPath &) override;

    std::shared_ptr<uiui::CollectionView> list_;
    std::shared_ptr<Fade> fade_;
    std::shared_ptr<Source> source_;
    std::vector<std::string> order_;
    std::map<std::string, Item> items_;
    std::string selected_;
    Select select_;
    bool live_ = false;
};

} // namespace os_shell::agent
