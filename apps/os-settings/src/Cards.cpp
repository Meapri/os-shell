#include "Cards.h"
#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Views/CollectionViewCompositionalLayout/CollectionViewCompositionalLayout.h"
#include "UiUi/Views/CollectionViewList/CollectionLayoutListConfiguration.h"
#include <algorithm>

namespace settings {
using namespace uiui;

namespace {
// Of what stands on one line, on two, and in the sidebar
constexpr double kRow = 40, kDetailedRow = 48, kSection = 36;
constexpr double kIconLine = 20, kTwoLines = 31; // of what is in them: a sign's line, or the writing
// The SDK sets an accessory 8 from the edge of its card. A box is that much wider than what the page puts in it, so that
// both ends of a row keep 16.
constexpr double kTail = 8;

std::shared_ptr<CollectionView> makeList(CollectionLayoutListAppearance appearance, Color rule) {
    CollectionLayoutListConfiguration configuration(appearance);
    configuration.backgroundColor = Color::clear();
    configuration.separatorConfiguration.color = std::move(rule);
    if (appearance == CollectionLayoutListAppearance::InsetGrouped)
        configuration.headerMode = CollectionLayoutListHeaderMode::FirstItemInSection;
    auto view = std::make_shared<CollectionView>(CollectionViewCompositionalLayout::list(configuration));
    view->setBackgroundColor(Color::clear());
    view->setShowsHorizontalScrollIndicator(false);
    view->setDelaysContentTouches(false);
    view->setBounces(false);
    return view;
}

void setIcon(ListContentConfiguration &content, const Picture &icon, double size, Color tint) {
    if (!icon) return;
    content.image = icon;
    content.imageProperties.preferredSymbolConfiguration =
        ImageSymbolConfiguration::withPointSize(size, ImageSymbolWeight::Medium);
    content.imageProperties.tintColor = tint;
    content.imageProperties.reservedLayoutSize = {kIconColumn, kIconLine}; // as high whatever the sign
    content.imageToTextPadding = kIconGap;
}
} // namespace

// ---- Cards ----

std::shared_ptr<Cards> Cards::create() {
    auto cards = std::shared_ptr<Cards>(new Cards);
    cards->view_->setDataSource(cards);
    return cards;
}

// The rule follows the appearance by itself, since the layout keeps the one color it was made with.
Cards::Cards()
    : view_(makeList(CollectionLayoutListAppearance::InsetGrouped, Color::dynamic([](const TraitCollection &traits) {
          return Theme(traits.userInterfaceStyle == UserInterfaceStyle::Dark).rule;
      }))),
      cells_([this](Cell &cell, const IndexPath &, const Item &item) { fill(cell, item); }) {
    view_->setAllowsSelection(false);
}

bool Cards::Item::sameAs(const Item &other) const {
    return kind == other.kind && row.title == other.row.title && row.detail == other.row.detail &&
           row.icon == other.row.icon && row.box == other.row.box && row.strong == other.row.strong &&
           box == other.box && dark == other.dark;
}

void Cards::begin(const Theme &theme) {
    theme_ = theme;
    next_.clear();
    nextBoxes_.clear();
}

Node Cards::add(Kind kind, const Row &row, bool startsSection) {
    if (startsSection || next_.empty()) next_.emplace_back();
    // Named by what they say, so that a row that moves keeps its controls. Two of the same name are told apart.
    std::string key = kind == Kind::Row ? next_.back().front().row.title + "/" + (row.key.empty() ? row.title : row.key) :
                      kind == Kind::Header ? row.title : "note";
    if (row.box.width > 0)
        while (nextBoxes_.contains(key)) key += "'";
    Item item{key, kind, row, nullptr, theme_.dark};
    if (row.box.width > 0) {
        const auto old = boxes_.find(key);
        item.box = old != boxes_.end() ? old->second : std::make_shared<View>();
        const ipr::Rect wanted{0, 0, row.box.width + kTail, row.box.height};
        if (item.box->bounds() != wanted) item.box->setBounds(wanted);
        nextBoxes_.emplace(key, item.box);
    }
    next_.back().push_back(item);
    return item.box;
}

Node Cards::group(const std::string &title, ipr::Size box) { return add(Kind::Header, {.title = title, .box = box}, true); }
Node Cards::row(const Row &row) { return add(Kind::Row, row, false); }

void Cards::note(const std::string &text, Picture icon) {
    if (!text.empty()) add(Kind::Note, {.title = text, .icon = std::move(icon)}, true);
}

bool Cards::movesRows() const {
    return !std::ranges::equal(next_, shown_, [](const auto &a, const auto &b) {
        return std::ranges::equal(a, b, [](const Item &x, const Item &y) { return x.key == y.key && x.kind == y.kind; });
    });
}

void Cards::postpone() {
    boxes_.merge(nextBoxes_); // the next pass fills in the same ones
    nextBoxes_.clear();
    next_.clear();
}

void Cards::commit() {
    const bool same = !movesRows();
    boxes_.swap(nextBoxes_);
    nextBoxes_.clear();
    shown_.swap(next_);
    const auto &before = next_;
    changed_.clear();
    for (size_t s = 0; same && s < shown_.size(); ++s)
        for (size_t i = 0; i < shown_[s].size(); ++i)
            if (!shown_[s][i].sameAs(before[s][i])) changed_.push_back({s, i});
    if (!same) {
        view_->reloadData();
    } else if (!changed_.empty()) {
        // Not by reconfigureItemsAtIndexPaths: it crashes in the SDK while the layout waits for an update, as it does
        // after a change of theme (a separator asks for its cell while the view is without its data).
        View::performWithoutAnimation([&] {
            for (const auto &path : changed_)
                if (const auto cell = std::dynamic_pointer_cast<Cell>(view_->cellForItemAtIndexPath(path)))
                    fill(*cell, shown_[path.section][path.item]);
            view_->collectionViewLayout()->invalidateLayout(); // the new words may take another line
        });
    }
    next_.clear();
}

std::shared_ptr<CollectionViewCell> Cards::cellForItemAtIndexPath(CollectionView &view, const IndexPath &at) {
    return view.dequeueConfiguredReusableCell(cells_, at, shown_[at.section][at.item]);
}

void Cards::fill(Cell &cell, const Item &item) const {
    const Theme &t = theme_;
    const bool card = item.kind == Kind::Row;
    auto back = card ? BackgroundConfiguration::listGroupedCell() : BackgroundConfiguration::clear();
    if (card) back.backgroundColor = t.card;
    cell.setAutomaticallyUpdatesBackgroundConfiguration(false);
    cell.setBackgroundConfiguration(back);

    // The SDK's own row is never less than 52 high, a finger's. A heading may be as low as what is in it.
    auto content = ListContentConfiguration::groupedHeader();
    if (card) content.directionalLayoutMargins = ListContentConfiguration::cell().directionalLayoutMargins;
    if (!item.row.title.empty()) content.text = item.row.title;
    content.textProperties.color = item.kind == Kind::Note ? t.sub : t.ink;
    auto &margins = content.directionalLayoutMargins;
    if (item.kind == Kind::Header) {
        content.textProperties.font = font(type::strong);
        content.textProperties.numberOfLines = 1;
        // A button at the end of a heading keeps clear of the card under it
        margins.top = item.box ? 10 : 12;
        margins.bottom = item.box ? 11 : 6;
    } else if (item.kind == Kind::Note) {
        content.textProperties.font = font(type::meta);
        setIcon(content, item.row.icon, 12, t.ink);
        content.imageProperties.reservedLayoutSize = {16, 0};
        content.imageToTextPadding = 6;
        margins.top = 0;
        margins.bottom = 4;
    } else {
        content.textProperties.font = font(item.row.strong ? type::name : type::control);
        content.textProperties.numberOfLines = 1;
        if (!item.row.detail.empty()) {
            content.secondaryText = item.row.detail;
            content.secondaryTextProperties.font = font(type::meta);
            content.secondaryTextProperties.color = t.sub;
            content.textToSecondaryTextVerticalPadding = 1;
        }
        setIcon(content, item.row.icon, 13.5, t.ink);
        margins.top = margins.bottom = item.row.detail.empty() ? (kRow - kIconLine) / 2 : (kDetailedRow - kTwoLines) / 2;
    }
    cell.setContentConfiguration(std::make_shared<ListContentConfiguration>(content));

    // Setting an accessory again takes its view out of the window for a moment, and a control in it would lose the
    // finger or the animation it is in.
    const auto &now = cell.accessories();
    const auto holder = item.box ? item.box->superview() : nullptr;
    const bool held = item.box ? now.size() == 1 && now.front().view == item.box && holder &&
                                     holder->superview().get() == &cell &&
                                     now.front().reservedLayoutWidth == item.row.box.width + kTail
                               : now.empty();
    if (held) {
        cell.setNeedsLayout();
        return;
    }
    std::vector<CellAccessory> all;
    if (item.box) {
        all.push_back(CellAccessory::customView(item.box, CellAccessoryPlacement::Trailing));
        all.back().reservedLayoutWidth = item.row.box.width + kTail;
    }
    cell.setAccessories(std::move(all));
}

std::optional<IndexPath> Cards::pathOf(const Node &box) const {
    for (size_t s = 0; s < shown_.size(); ++s)
        for (size_t i = 0; i < shown_[s].size(); ++i)
            if (box && shown_[s][i].box == box) return IndexPath{s, i};
    return std::nullopt;
}

void Cards::reveal(const Node &box) {
    const auto path = pathOf(box);
    const auto attributes = path ? view_->layoutAttributesForItemAtIndexPath(*path) : nullptr;
    if (!attributes) return;
    // The first row of a card brings its heading along
    auto frame = attributes->frame();
    const double above = path->item == 1 ? 38 : 12;
    frame.origin.y -= above;
    frame.size.height += above + 12;
    view_->scrollRectToVisible(frame, false);
    view_->layoutIfNeeded();
}

std::optional<ipr::Point> Cards::locate(const Node &view, ipr::Point point, const Node &window) {
    for (auto box = view; box; box = box->superview()) {
        const auto path = pathOf(box);
        if (!path) {
            const auto frame = frameOf(*box);
            point = {point.x * scaleOf(*box) + frame.origin.x, point.y * scaleOf(*box) + frame.origin.y};
            continue;
        }
        const auto attributes = view_->layoutAttributesForItemAtIndexPath(*path);
        if (!attributes) return std::nullopt;
        const auto frame = attributes->frame();
        const auto size = box->bounds().size;
        return view_->convertPointToView({frame.origin.x + frame.size.width - kTail - size.width + point.x,
                                          frame.origin.y + (frame.size.height - size.height) / 2 + point.y}, window);
    }
    return std::nullopt;
}

// ---- Sections ----

class SectionList::Cell final : public CollectionViewListCell {
    public:
    void show(Section section, std::shared_ptr<const Theme> theme) {
        theme_ = std::move(theme);
        if (!hover_) {
            hover_ = std::make_shared<HoverGestureRecognizer>();
            hover_->addTarget(std::static_pointer_cast<Cell>(shared_from_this()), &Cell::hovered);
            addGestureRecognizer(hover_);
        }
        const auto &info = infoOf(section);
        auto content = ListContentConfiguration::sidebarHeader(); // which has no least height, as in Cards::fill
        content.directionalLayoutMargins.top = content.directionalLayoutMargins.bottom = (kSection - kIconLine) / 2;
        content.text = info.title;
        content.textProperties.font = font(type::section);
        content.textProperties.color = theme_->ink;
        content.textProperties.adjustsFontSizeToFitWidth = false;
        setIcon(content, symbol(info.symbol, 13.5), 13.5, theme_->ink);
        setAutomaticallyUpdatesBackgroundConfiguration(false);
        setContentConfiguration(std::make_shared<ListContentConfiguration>(content));
        paint(configurationState());
    }

    private:
    void hovered() {
        const auto state = hover_->state();
        const bool over = state == GestureState::Began || state == GestureState::Changed;
        if (over == over_) return;
        over_ = over;
        View::animate(over ? .08 : .11, 0, {AnimationCurve::EaseOut}, [this] { paint(configurationState()); });
    }
    void updateConfiguration(const CellConfigurationState &state) override {
        CollectionViewListCell::updateConfiguration(state);
        if (theme_) paint(state);
    }
    // The SDK's sidebar shape in a grey without blue. A change of selection runs in the SDK's own spring.
    void paint(const CellConfigurationState &state) {
        auto back = BackgroundConfiguration::listSidebarCell();
        const float full = theme_->chosen.components().alpha;
        back.backgroundColor = state.isSelected || state.isHighlighted ? theme_->chosen :
                               theme_->chosen.withAlphaComponent(over_ ? full * .5f : 0);
        setBackgroundConfiguration(back);
    }
    std::shared_ptr<const Theme> theme_;
    std::shared_ptr<HoverGestureRecognizer> hover_;
    bool over_ = false;
};

std::shared_ptr<SectionList> SectionList::create(std::function<void(Section)> open) {
    auto list = std::shared_ptr<SectionList>(new SectionList(std::move(open)));
    list->view_->setDataSource(list);
    list->view_->setDelegate(list);
    return list;
}

SectionList::SectionList(std::function<void(Section)> open)
    : open_(std::move(open)), view_(makeList(CollectionLayoutListAppearance::Sidebar, Color::clear())),
      cells_([this](Cell &cell, const IndexPath &, const Section &section) { cell.show(section, theme_); }) {
    for (const auto &entry : kList) {
        if (entry.startsGroup || groups_.empty()) groups_.emplace_back();
        groups_.back().push_back(entry.section);
    }
}

void SectionList::setTheme(const Theme &theme) {
    if (themed_ && theme_->dark == theme.dark && theme_->chosen == theme.chosen) return;
    themed_ = true;
    theme_ = std::make_shared<Theme>(theme);
    View::performWithoutAnimation([&] { // by hand, for the reason in Cards::commit
        for (const auto &entry : kList)
            if (const auto cell = std::dynamic_pointer_cast<Cell>(cellOf(entry.section))) cell->show(entry.section, theme_);
    });
}

IndexPath SectionList::pathOf(Section section) const {
    for (size_t s = 0; s < groups_.size(); ++s)
        for (size_t i = 0; i < groups_[s].size(); ++i)
            if (groups_[s][i] == section) return {s, i};
    return {0, 0};
}

void SectionList::select(Section section, bool animated) {
    const auto path = pathOf(section);
    view_->selectItemAtIndexPath(path, animated, CollectionViewScrollPosition::None);
    if (const auto attributes = view_->layoutAttributesForItemAtIndexPath(path))
        view_->scrollRectToVisible(attributes->frame(), animated);
}

Node SectionList::cellOf(Section section) { return view_->cellForItemAtIndexPath(pathOf(section)); }

std::shared_ptr<CollectionViewCell> SectionList::cellForItemAtIndexPath(CollectionView &view, const IndexPath &at) {
    return view.dequeueConfiguredReusableCell(cells_, at, groups_[at.section][at.item]);
}

// The window decides what is open and selects it here, by the mouse as by the keyboard.
bool SectionList::shouldSelectItemAtIndexPath(CollectionView &, const IndexPath &at) {
    open_(groups_[at.section][at.item]);
    return false;
}
} // namespace settings
