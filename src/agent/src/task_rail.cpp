#include "task_rail.hpp"

#include "UiUi/Views/CollectionViewCompositionalLayout/CollectionViewCompositionalLayout.h"
#include "UiUi/Views/CollectionViewListCell/CollectionViewListCell.h"

#include <utility>

namespace os_shell::agent {
using namespace uiui;

namespace {
// The pill reaches 12 points past the writing on it, which starts where the list's title does.
constexpr double kPill = kBleed, kSign = kPill + 12, kText = kSign + 27;

const char *statusSymbol(const std::string &status) {
    return status == "error" ? "exclamationmark.circle.fill"
           : status == "cancelled" ? "minus.circle.fill" : "checkmark.circle.fill";
}
} // namespace

class TaskRail::Cell final : public CollectionViewListCell {
    public:
    void present(const Item &item, bool live) {
        if (!title_) build();
        title_->setText(item.title);
        detail_->setText(item.detail);
        const bool running = item.status == "running";
        state_->setHidden(running);
        if (!running) state_->setImage(symbol(statusSymbol(item.status), 15));
        setBusy(spinner_, running && live);
        setNeedsLayout();
    }

    void rest() {
        if (spinner_) setBusy(spinner_, false);
    }

    void setSelected(bool selected) override {
        CollectionViewListCell::setSelected(selected);
        paint();
    }

    void setHighlighted(bool highlighted) override {
        CollectionViewListCell::setHighlighted(highlighted);
        paint();
    }

    void prepareForReuse() override {
        rest();
        CollectionViewListCell::prepareForReuse();
    }

    protected:
    void layoutSubviews() override {
        CollectionViewListCell::layoutSubviews();
        if (!title_) return;
        const double width = bounds().size.width;
        pill_->setFrame({kPill, 2, width - 2 * kPill, kRow - 4});
        placeIcon(state_, {kSign, kRow / 2 - 10, 20, 20});
        spinner_->setFrame({kSign, kRow / 2 - 10, 20, 20});
        title_->setFrame({kText, 6, width - kText - kSign, 18});
        detail_->setFrame({kText, 24, width - kText - kSign, 15});
    }

    private:
    void build() {
        setAutomaticallyUpdatesBackgroundConfiguration(false);
        setBackgroundConfiguration(BackgroundConfiguration::clear());
        const auto content = contentView();
        pill_ = place(content, std::make_shared<View>());
        pill_->setBackgroundColor(ink::fill());
        pill_->layer()->setCornerRadius(13);
        pill_->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
        pill_->setUserInteractionEnabled(false);
        lift(*pill_);
        state_ = place(content, makeIcon());
        spinner_ = place(content, makeSpinner());
        title_ = place(content, makeLabel(font(12.5)));
        detail_ = place(content, makeLabel(font(11), ink::sub()));
        paint();
    }

    void paint() {
        if (!pill_) return;
        pill_->setHidden(!isSelected() && !isHighlighted());
        pill_->setAlpha(isSelected() ? 1 : .5);
        // The pill is brighter than the glass around it: white writing needs all of its ink there.
        detail_->setTextColor(isSelected() ? ink::primary() : ink::sub());
    }

    ViewPtr pill_;
    IconPtr state_;
    SpinnerPtr spinner_;
    LabelPtr title_, detail_;
};

std::shared_ptr<TaskRail> TaskRail::create(double width, Select select) {
    auto rail = std::make_shared<TaskRail>();
    rail->select_ = std::move(select);
    const CollectionLayoutSize row{CollectionLayoutDimension::fractionalWidth(1), CollectionLayoutDimension::absolute(kRow)};
    const auto section = CollectionLayoutSection::make(
        CollectionLayoutGroup::horizontal(row, {CollectionLayoutItem::make(row)}));
    section->setContentInsetsReference(ContentInsetsReference::None);
    auto &list = rail->list_;
    list = std::make_shared<CollectionView>(std::make_shared<CollectionViewCompositionalLayout>(section));
    list->setFrame({0, 0, width, 400});
    list->setBackgroundColor(Color::clear());
    list->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
    list->topEdgeEffect().setHidden(true);
    list->setShowsHorizontalScrollIndicator(false);
    list->setDelaysContentTouches(false);
    list->registerCellClass<Cell>("task");
    rail->source_ = Source::make(list, [weak = rail->weak_from_this()](CollectionView &view, const IndexPath &path,
                                                                       const std::string &id) {
        auto cell = view.dequeueReusableCell<Cell>("task", path);
        if (const auto self = weak.lock()) cell->present(self->items_[id], self->live_);
        return cell;
    });
    rail->fade_ = Fade::around(list);
    list->setDelegate(rail);
    return rail;
}

void TaskRail::setFrame(ipr::Rect frame) {
    fade_->setFrame(frame);
    list_->setFrame(fade_->bounds());
}

void TaskRail::present(const std::vector<os_services::AgentTask> &tasks, const std::string &selection, bool live) {
    std::vector<std::string> order;
    std::map<std::string, Item> items;
    const auto now = wallClockMs();
    for (const auto &task : tasks) {
        order.push_back(task.id);
        items[task.id] = {task.title(), task.status, taskDetail(task, now)};
    }
    const bool moved = order != order_, woke = std::exchange(live_, live) != live;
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
        if (before == previous.end() || (!woke && before->second == items_[*id])) continue;
        if (auto cell = std::dynamic_pointer_cast<Cell>(list_->cellForItemAtIndexPath(path)))
            cell->present(items_[*id], live_);
    }
    fade_->update();
    if (!moved && selected_ == selection) return;
    selected_ = selection;
    if (const auto path = source_->indexPathForItemIdentifier(selection)) {
        list_->selectItemAtIndexPath(*path, false, CollectionViewScrollPosition::None);
        list_->scrollRectToVisible({0, double(path->item) * kRow, 1, kRow}, false);
    }
}

void TaskRail::rest() {
    live_ = false;
    for (const auto &path : list_->indexPathsForVisibleItems())
        if (auto cell = std::dynamic_pointer_cast<Cell>(list_->cellForItemAtIndexPath(path))) cell->rest();
}

void TaskRail::didSelectItemAtIndexPath(CollectionView &, const IndexPath &path) {
    const auto id = source_->itemIdentifierForIndexPath(path);
    if (!id) return;
    selected_ = *id;
    select_(*id);
}

} // namespace os_shell::agent
