// The SDK's own list, in the two forms the window has: the cards of a page, and the sections in the sidebar.
#pragma once

#include "Options.h"
#include "Style.h"
#include "UiUi/Views/CollectionView/CollectionView.h"
#include "UiUi/Views/CollectionViewListCell/CollectionViewListCell.h"
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace settings {
inline constexpr double kIconColumn = 27, kIconGap = 7; // of a row, before its words

// What stands on a card. Text is the cell's; a control lives in a box at its end, which the page fills in and which
// outlives every update, so nothing that is being touched is ever replaced.
struct Row {
    std::string title{}, detail{};
    Picture icon{};
    ipr::Size box{}; // of what stands at the end of the row
    bool strong = false;
    std::string key{}; // when the title says something that changes
};

class Cards final : public uiui::CollectionViewDataSource {
    public:
    static std::shared_ptr<Cards> create();
    const std::shared_ptr<uiui::CollectionView> &view() const { return view_; }

    // In reading order, between begin() and commit(). A box is null when the row has none.
    void begin(const Theme &theme);
    Node group(const std::string &title, ipr::Size box = {});
    Node row(const Row &row);
    void note(const std::string &text, Picture icon = {}); // between two cards
    // Whether commit() would set rows anew rather than change what stands in them
    bool movesRows() const;
    void commit();
    // Leaves the list as it is until a later pass, with the boxes of both. What is being touched in a row would
    // lose the finger when the rows are set anew.
    void postpone();

    // Scrolls the row with this box into sight
    void reveal(const Node &box);
    // Where a point of a view in one of the boxes is in `window`, even when its row is out of sight
    std::optional<ipr::Point> locate(const Node &view, ipr::Point point, const Node &window);

    private:
    enum class Kind { Header, Row, Note };
    struct Item {
        std::string key;
        Kind kind = Kind::Row;
        Row row;
        Node box;
        bool dark = false;
        bool sameAs(const Item &other) const;
    };
    using Cell = uiui::CollectionViewListCell;

    Cards();
    size_t numberOfSections(uiui::CollectionView &) override { return shown_.size(); }
    size_t numberOfItemsInSection(uiui::CollectionView &, size_t section) override { return shown_[section].size(); }
    std::shared_ptr<uiui::CollectionViewCell> cellForItemAtIndexPath(uiui::CollectionView &,
                                                                     const uiui::IndexPath &) override;
    void fill(Cell &cell, const Item &item) const;
    Node add(Kind kind, const Row &row, bool startsSection);
    std::optional<uiui::IndexPath> pathOf(const Node &box) const;

    std::shared_ptr<uiui::CollectionView> view_;
    uiui::CollectionView::CellRegistration<Cell, Item> cells_;
    std::vector<std::vector<Item>> shown_, next_;
    std::vector<uiui::IndexPath> changed_;
    std::map<std::string, Node> boxes_, nextBoxes_;
    Theme theme_{false};
};

class SectionList final : public uiui::CollectionViewDataSource, public uiui::CollectionViewDelegate {
    public:
    static std::shared_ptr<SectionList> create(std::function<void(Section)> open);
    const std::shared_ptr<uiui::CollectionView> &view() const { return view_; }
    void setTheme(const Theme &theme);
    void select(Section section, bool animated);
    Node cellOf(Section section);

    private:
    class Cell;
    explicit SectionList(std::function<void(Section)> open);
    size_t numberOfSections(uiui::CollectionView &) override { return groups_.size(); }
    size_t numberOfItemsInSection(uiui::CollectionView &, size_t section) override { return groups_[section].size(); }
    std::shared_ptr<uiui::CollectionViewCell> cellForItemAtIndexPath(uiui::CollectionView &,
                                                                     const uiui::IndexPath &) override;
    bool shouldSelectItemAtIndexPath(uiui::CollectionView &, const uiui::IndexPath &) override;
    uiui::IndexPath pathOf(Section section) const;

    std::vector<std::vector<Section>> groups_;
    std::function<void(Section)> open_;
    std::shared_ptr<uiui::CollectionView> view_;
    uiui::CollectionView::CellRegistration<Cell, Section> cells_;
    std::shared_ptr<Theme> theme_ = std::make_shared<Theme>(false);
    bool themed_ = false;
};
} // namespace settings
