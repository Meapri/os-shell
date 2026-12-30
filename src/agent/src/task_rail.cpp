#include "task_rail.hpp"

#include "UiUi/Menus/ContextMenuConfiguration/ContextMenuConfiguration.h"
#include "UiUi/Views/CollectionViewCompositionalLayout/CollectionViewCompositionalLayout.h"
#include "UiUi/Views/CollectionViewListCell/CollectionViewListCell.h"

#include <algorithm>

namespace os_shell::agent {
using namespace uiui;

namespace {
constexpr double kEdge = 24, kText = 56, kTitleY = 9;
constexpr double kDot = 4, kDotRoom = 8;

const char *statusSymbol(const std::string &status) {
    return status == "running" ? "ellipsis" : status == "error" ? "exclamationmark.circle"
           : status == "cancelled" ? "minus.circle" : "checkmark";
}
} // namespace

class TaskRail::Cell final : public CollectionViewListCell {
    public:
    void present(const Item &item) {
        if (!title_) build();
        title_->setText(item.title);
        detail_->setText(item.detail);
        state_->setSymbol(statusSymbol(item.status));
        state_->setColor(item.status == "error" ? ink::danger() : ink::primary());
        paint(false);
    }

    void setSelected(bool selected) override {
        CollectionViewListCell::setSelected(selected);
        paint(false);
    }

    void setHighlighted(bool highlighted) override {
        CollectionViewListCell::setHighlighted(highlighted);
        paint(false);
    }

    void prepareForReuse() override {
        hovered_ = false;
        CollectionViewListCell::prepareForReuse();
    }

    protected:
    void layoutSubviews() override {
        CollectionViewListCell::layoutSubviews();
        if (!title_) return;
        const double width = bounds().size.width;
        wash_->setFrame({12, 2, width - 24, kRowHeight - 4});
        state_->setFrame({kEdge, 11, 20, 20});
        title_->setFrame({kText, kTitleY, width - kText - kEdge - kDotRoom, 24});
        detail_->setFrame({kText, 33, width - kText - kEdge, 20});
        placeDot();
    }

    private:
    void build() {
        setAutomaticallyUpdatesBackgroundConfiguration(false);
        setBackgroundConfiguration(BackgroundConfiguration::clear());
        const auto content = contentView();
        wash_ = makeFill(Color::clear(), 12);
        wash_->setUserInteractionEnabled(false);
        state_ = InkIcon::create({}, 16, ink::primary());
        title_ = InkText::create(font(15), ink::primary());
        detail_ = InkText::create(font(14), ink::sub());
        dot_ = makeFill(ink::point(), kDot / 2);
        dot_->layer()->setCornerCurve(ipr::CornerCurve::Circular);
        dot_->setUserInteractionEnabled(false);
        for (const ViewPtr &part : {wash_, ViewPtr(state_), ViewPtr(title_), ViewPtr(detail_), dot_})
            content->addSubview(part);
        hover_ = Hover::install(*this, [this](bool inside) {
            hovered_ = inside;
            paint(true);
        });
    }

    void paint(bool animated) {
        if (!title_) return;
        title_->setFont(font(15, isSelected() ? FontWeight::Semibold : FontWeight::Medium));
        const auto color = isSelected() ? ink::chosen(hovered_, isHighlighted())
                           : isHighlighted() ? ink::press() : hovered_ ? ink::hover() : Color::clear();
        wash(wash_, color, hovered_, animated);
        placeDot();
    }

    // After the last letter of the chosen name, on its baseline. A name cut short ends in an ellipsis already.
    void placeDot() {
        const auto tail = isSelected() ? title_->tail() : std::nullopt;
        dot_->setHidden(!tail || tail->truncated);
        if (!tail) return;
        dot_->setFrame({kText + tail->x + 6 - kDot / 2, kTitleY + tail->baseline - 2 - kDot / 2, kDot, kDot});
    }

    ViewPtr wash_, dot_;
    IconPtr state_;
    TextPtr title_, detail_;
    std::shared_ptr<Hover> hover_;
    bool hovered_ = false;
};

std::shared_ptr<TaskRail> TaskRail::create(double width, Actions actions) {
    auto rail = std::make_shared<TaskRail>();
    rail->actions_ = std::move(actions);
    const CollectionLayoutSize row{CollectionLayoutDimension::fractionalWidth(1),
                                   CollectionLayoutDimension::absolute(kRowHeight)};
    const auto section = CollectionLayoutSection::make(
        CollectionLayoutGroup::horizontal(row, {CollectionLayoutItem::make(row)}));
    section->setContentInsetsReference(ContentInsetsReference::None);
    auto &list = rail->list_;
    list = std::make_shared<CollectionView>(std::make_shared<CollectionViewCompositionalLayout>(section));
    list->setFrame({0, 0, width, 400});
    list->setBackgroundColor(Color::clear());
    list->setShowsHorizontalScrollIndicator(false);
    list->setDelaysContentTouches(false);
    list->topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
    list->registerCellClass<Cell>("task");
    rail->source_ = Source::make(list, [weak = rail->weak_from_this()](CollectionView &view, const IndexPath &path,
                                                                       const std::string &id) {
        auto cell = view.dequeueReusableCell<Cell>("task", path);
        if (const auto self = weak.lock()) cell->present(self->items_[id]);
        return cell;
    });
    list->setDelegate(rail);
    return rail;
}

void TaskRail::present(const std::vector<os_services::AgentTask> &tasks, const std::string &selection) {
    std::vector<std::string> order;
    std::map<std::string, Item> items;
    const auto now = wallClockMs();
    for (const auto &task : tasks) {
        const auto when = relativeTime(task.createdAtMs, now);
        order.push_back(task.id);
        items[task.id] = {task.title(), task.status, statusLabel(task) + (when.empty() ? "" : " · " + when)};
    }
    const bool moved = order != order_;
    const auto previous = std::exchange(items_, std::move(items));
    if (moved) {
        order_ = std::move(order);
        Source::Snapshot snapshot;
        snapshot.appendSections({0});
        snapshot.appendItems(order_, 0);
        source_->apply(snapshot, false);
    }
    for (const auto &path : list_->indexPathsForVisibleItems()) {
        const auto id = source_->itemIdentifierForIndexPath(path);
        const auto before = id ? previous.find(*id) : previous.end();
        if (before == previous.end() || before->second == items_[*id]) continue;
        if (auto cell = std::dynamic_pointer_cast<Cell>(list_->cellForItemAtIndexPath(path))) cell->present(items_[*id]);
    }
    if (!moved && selected_ == selection) return;
    selected_ = selection;
    if (const auto path = source_->indexPathForItemIdentifier(selection)) {
        list_->selectItemAtIndexPath(*path, false, CollectionViewScrollPosition::None);
        list_->scrollRectToVisible({0, double(path->item) * kRowHeight, 1, kRowHeight}, false);
    }
}

void TaskRail::didSelectItemAtIndexPath(CollectionView &, const IndexPath &path) {
    const auto id = source_->itemIdentifierForIndexPath(path);
    if (!id) return;
    selected_ = *id;
    actions_.select(*id);
}

std::shared_ptr<ContextMenuConfiguration> TaskRail::contextMenuConfigurationForItemsAtIndexPaths(
    CollectionView &, const std::vector<IndexPath> &paths, ipr::Point) {
    const auto id = paths.empty() ? std::nullopt : source_->itemIdentifierForIndexPath(paths.front());
    if (!id) return nullptr;
    return ContextMenuConfiguration::create(*id, [menu = actions_.menu, id = *id](const auto &) { return menu(id); });
}

} // namespace os_shell::agent
