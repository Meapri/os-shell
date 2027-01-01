#include "os_shell/menus/start_menu_panel.hpp"

#include "kit.hpp"
#include "os_shell/glass.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include "UiUi/Gestures/TapGestureRecognizer/TapGestureRecognizer.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Menus/Action/Action.h"
#include "UiUi/Menus/ContextMenuInteraction/ContextMenuInteraction.h"
#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "UiUi/Views/CollectionViewCompositionalLayout/CollectionViewCompositionalLayout.h"
#include "UiUi/Views/CollectionViewDiffableDataSource/CollectionViewDiffableDataSource.h"

#include <malloc.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <unordered_set>
#include <utility>

// One sheet above the start of the bar. The field and three buttons stay at its foot; above them is one page: the pinned
// apps with what the agent is doing, all apps, or what was found.
namespace os_shell {
namespace {
using namespace menus;
using namespace uiui;
using Section = StartSection;

constexpr double kMost = 540;       // of the sheet, on a screen that has the room
constexpr double kInner = kStartWidth - 2 * kStartPad;
constexpr double kPageRoom = 6;     // the page passes this far below the heading
constexpr double kSearchTop = 20;   // results need no heading
constexpr double kTileIcon = 36, kRowIcon = 26, kWordHeight = 28;
constexpr double kEnter = .16, kLeave = .11, kRise = 6;

// ---- The page ----

struct Item {
    std::string key; // section and id: the same app is pinned and in the list
    Section section;
    Entry entry;
    bool isApp() const { return entry.kind == Entry::Kind::App && !entry.id.empty(); }
};

Item makeItem(Section section, Entry entry) {
    // The agent's id is what is typed, and its row stays the same while that changes
    auto key = std::to_string(int(section)) + ':' + (section == Section::Agent ? std::string() : entry.id);
    return {std::move(key), section, std::move(entry)};
}

// An app above its name
class TileCell final : public CollectionViewCell {
public:
    std::function<void()> onMore;

    void show(const Item &item, std::shared_ptr<const Image> icon) {
        prepare();
        letter_->setHidden(bool(icon));
        if (!icon) letter_->setText(firstLetter(item.entry.title));
        icon_->setImage(std::move(icon));
        name_->setText(item.entry.title);
    }
    void setMore(bool shown) { more_->setHidden(!shown); }
    void prepareForReuse() override {
        CollectionViewCell::prepareForReuse();
        icon_->setImage(nullptr);
    }

private:
    void prepare() {
        if (icon_->superview()) return;
        auto &content = *contentView();
        const double middle = std::round(kAppTile / 2);
        put(content, icon_, {middle - kTileIcon / 2, 6, kTileIcon, kTileIcon});
        icon_->setUserInteractionEnabled(false);
        icon_->setContentGravity(ipr::ContentGravity::ResizeAspect);
        put(content, letter_, menus::frameOf(*icon_));
        put(content, name_, {2, 53, kAppTile - 4, 15});
        more_ = put(content, PanelButton::round("ellipsis", 22, 11, [this] { if (onMore) onMore(); }), {kAppTile - 23, 0, 22, 22});
        more_->setHidden(true);
        setBackgroundConfiguration(BackgroundConfiguration::clear());
    }

    std::shared_ptr<ImageView> icon_ = std::make_shared<ImageView>();
    std::shared_ptr<Label> letter_ = makeLabel(19, FontWeight::Semibold, tone::ink(), TextAlignment::Center),
                           name_ = makeLabel(11.5, FontWeight::Medium, tone::ink(), TextAlignment::Center);
    std::shared_ptr<PanelButton> more_;
};

// An app that was found, the agent, or what the agent is doing
class RowCell final : public CollectionViewCell {
public:
    std::function<void()> onMore, onOpen;

    void show(const Item &item, std::shared_ptr<const Image> icon) {
        prepare();
        const bool task = item.section == Section::Task, app = item.isApp();
        const bool sentence = item.section == Section::Found && !app;
        letter_->setHidden(!app || icon);
        if (app && !icon) letter_->setText(firstLetter(item.entry.title));
        icon_->setHidden(!icon);
        icon_->setImage(std::move(icon));
        const bool running = task && item.entry.running;
        mark_->setHidden(app || sentence || running);
        mark_->show(task ? "checkmark.circle.fill" : "message");
        mark_->setFrame(task ? ipr::Rect{3, 10, 20, 20} : ipr::Rect{6, 7, kRowIcon, kRowIcon});
        if (running != spinner_->isAnimating()) running ? spinner_->startAnimating() : spinner_->stopAnimating();
        open_->setHidden(!task);
        open_->setTitle(std::string(running ? "보기" : "열기"));
        const double x = sentence ? 14 : task ? 32 : 42, width = kInner - x - (task ? 64 : app ? 38 : 8);
        const bool detailed = !item.entry.detail.empty() && item.section != Section::Agent;
        title_->setText(item.entry.title);
        title_->setFrame({x, detailed ? 4. : 12., width, 17});
        detail_->setHidden(!detailed);
        detail_->setText(item.entry.detail);
        detail_->setFrame({x, 21, width, 15});
    }
    void setMore(bool shown) { more_->setHidden(!shown); }
    void prepareForReuse() override {
        CollectionViewCell::prepareForReuse();
        icon_->setImage(nullptr);
    }

private:
    void prepare() {
        if (icon_->superview()) return;
        auto &content = *contentView();
        put(content, icon_, {6, 7, kRowIcon, kRowIcon});
        icon_->setUserInteractionEnabled(false);
        icon_->setContentGravity(ipr::ContentGravity::ResizeAspect);
        put(content, letter_, menus::frameOf(*icon_));
        content.addSubview(mark_);
        put(content, spinner_, {3, 10, 20, 20});
        spinner_->setColor(tone::ink());
        spinner_->setHidesWhenStopped(true);
        spinner_->stopAnimating();
        content.addSubview(title_);
        content.addSubview(detail_);
        open_ = put(content, PanelButton::create({.title = "보기", .symbol = {}}, [this] { if (onOpen) onOpen(); }), {kInner - 52, 6, 52, 28});
        more_ = put(content, PanelButton::round("ellipsis", 28, 13, [this] { if (onMore) onMore(); }, PanelButton::Look::Plain),
                    {kInner - 36, 6, 28, 28});
        more_->setHidden(true);
        setBackgroundConfiguration(BackgroundConfiguration::clear());
    }

    std::shared_ptr<ImageView> icon_ = std::make_shared<ImageView>();
    std::shared_ptr<SymbolView> mark_ = SymbolView::create({}, 15);
    std::shared_ptr<ActivityIndicatorView> spinner_ = std::make_shared<ActivityIndicatorView>(ActivityIndicatorViewStyle::Medium);
    std::shared_ptr<Label> letter_ = makeLabel(13, FontWeight::Semibold, tone::ink(), TextAlignment::Center),
                           title_ = makeLabel(12.5, FontWeight::Medium), detail_ = makeLabel(11, FontWeight::Medium, tone::sub());
    std::shared_ptr<PanelButton> open_, more_;
};

class Heading final : public CollectionReusableView {
public:
    void set(const std::string &text) {
        if (!title_->superview()) put(*this, title_, {0, 0, 300, 17});
        title_->setText(text);
    }

private:
    std::shared_ptr<Label> title_ = makeLabel(12.5, FontWeight::Semibold);
};

// One collection view that scrolls. Entries keep ids, never borrowed DesktopApp pointers, which the service invalidates
// on each rescan. What is chosen lies on one white pill behind the cells.
class AppPage final : public CollectionViewDelegate, public PointerInteractionDelegate {
public:
    enum class By { Program, Keyboard, Pointer };
    using Source = CollectionViewDiffableDataSource<int, std::string>;

    static std::shared_ptr<AppPage> create(IconCache &icons) {
        auto page = std::make_shared<AppPage>(icons);
        auto &grid = *page->grid;
        const std::weak_ptr<AppPage> weak = page;
        grid.registerCellClass<TileCell>("tile");
        grid.registerCellClass<RowCell>("row");
        grid.registerSupplementaryViewClass<Heading>("title", "title");
        CollectionViewCompositionalLayoutConfiguration configuration;
        configuration.contentInsetsReference = ContentInsetsReference::None;
        grid.setCollectionViewLayout(std::make_shared<CollectionViewCompositionalLayout>(
            [weak](size_t index, const CollectionLayoutEnvironment &) {
                const auto self = weak.lock();
                return section(self && index < self->groups_.size() ? self->groups_[index].section : Section::All);
            },
            configuration
        ));
        page->source_ = Source::make(page->grid, [weak](CollectionView &view, const IndexPath &path, const std::string &key) {
            const auto self = weak.lock();
            return self ? self->cell(view, path, key) : std::shared_ptr<CollectionViewCell>();
        });
        page->source_->setSupplementaryViewProvider([](CollectionView &view, const std::string &kind, const IndexPath &path) {
            auto heading = std::static_pointer_cast<Heading>(view.dequeueReusableSupplementaryView(kind, "title", path));
            heading->set("에이전트 작업");
            return heading;
        });
        grid.setDelegate(page);
        auto pointer = std::make_shared<PointerInteraction>(page);
        pointer->setPausesPointerUpdatesWhilePanning(false);
        grid.addInteraction(pointer);
        // The right button opens an app as a small window, so no menu may take it
        page->secondary_->setButtonMaskRequired(EventButtonMask::Secondary);
        page->secondary_->addTarget(page, &AppPage::secondaryClicked);
        grid.addGestureRecognizer(page->secondary_);
        grid.setClipsToBounds(true);
        grid.setContentInset({kPageRoom, 0, 0, 0});
        grid.setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
        grid.setShowsHorizontalScrollIndicator(false);
        grid.setAlwaysBounceVertical(false);
        grid.setDelaysContentTouches(false);
        grid.topEdgeEffect().setHidden(true);
        auto track = std::make_shared<View>();
        track->setUserInteractionEnabled(false);
        track->addSubview(page->pill_);
        grid.setBackgroundView(track);
        return page;
    }

    explicit AppPage(IconCache &icons) : icons_(icons) {}

    std::shared_ptr<CollectionView> grid = std::make_shared<CollectionView>(
        std::make_shared<CollectionViewCompositionalLayout>(section(Section::All)));
    std::function<void(size_t)> onOpen, onOpenSmall, onMore, onChosen;
    std::vector<Item> items;
    std::optional<size_t> chosen;

    const std::vector<StartGroup> &groups() const { return groups_; }

    // `again` draws what stays anew: names, icons and pins may have changed
    void load(std::vector<Item> next, bool again) {
        items = std::move(next);
        index_.clear();
        groups_.clear();
        chosen.reset();
        hovered_.reset();
        Source::Snapshot snapshot;
        for (size_t i = 0; i < items.size(); ++i) {
            const auto &item = items[i];
            index_[item.key] = i;
            if (groups_.empty() || groups_.back().section != item.section) {
                groups_.push_back({item.section, 0});
                snapshot.appendSections({int(item.section)});
            }
            ++groups_.back().count;
            snapshot.appendItems({item.key});
        }
        if (again) source_->applySnapshotUsingReloadData(snapshot);
        else source_->apply(snapshot, false);
        grid->layoutIfNeeded();
    }

    void choose(std::optional<size_t> index, By by) {
        if (index && *index >= items.size()) index.reset();
        chosen = index;
        if (by != By::Pointer) {
            hovered_.reset();
            if (index) reveal(*index);
        }
        refresh();
        if (onChosen) onChosen(chosen.value_or(items.size()));
    }

    // The keyboard is on something beside the page
    void setElsewhere(bool elsewhere) {
        elsewhere_ = elsewhere;
        refresh();
    }

    std::optional<size_t> first(Section section) const {
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].section == section) return i;
        return {};
    }
    std::optional<size_t> find(const std::string &key) const {
        const auto found = index_.find(key);
        return found == index_.end() ? std::nullopt : std::optional(found->second);
    }

    void scroll(double y) {
        const double least = grid->minimumContentOffset().y;
        grid->setContentOffset({0, std::clamp(y, least, std::max(least, grid->maximumContentOffset().y))});
        grid->layoutIfNeeded();
        placePill();
    }
    void scrollToTop() { scroll(-kPageRoom); }

    ipr::Rect rect(size_t index) const {
        const auto at = startItem(groups_, index);
        return {at.x, at.y, at.width, at.height};
    }

    void placePill() {
        const bool shown = chosen && *chosen < items.size() && !elsewhere_ && canOpen(*chosen);
        pill_->setHidden(!shown);
        if (!shown) return;
        auto frame = rect(*chosen);
        frame.origin.y -= grid->contentOffset().y;
        if (columnsOf(items[*chosen].section) > 1) frame = {frame.origin.x + frame.size.width / 2 - 26, frame.origin.y - 2, 52, 52};
        menus::placePill(*pill_, frame);
    }

    void reset() {
        hovered_.reset();
        filter_.reset();
        elsewhere_ = false;
        pill_->forceUnliftWithoutAnimations();
    }

private:
    static std::shared_ptr<CollectionLayoutSection> section(Section kind) {
        using Dimension = CollectionLayoutDimension;
        const bool tiles = columnsOf(kind) > 1;
        const auto height = Dimension::absolute(tiles ? kAppTileHeight : kStartRow);
        const auto item = CollectionLayoutItem::make({tiles ? Dimension::absolute(kAppTile) : Dimension::fractionalWidth(1), height});
        const auto group = CollectionLayoutGroup::horizontal({Dimension::fractionalWidth(1), height}, item, columnsOf(kind));
        const auto section = CollectionLayoutSection::make(group);
        section->setContentInsets({0, kStartPad, tiles ? kStartSectionGap : 0, kStartPad});
        if (kind == Section::Task)
            section->setBoundarySupplementaryItems({CollectionLayoutBoundarySupplementaryItem::make(
                {Dimension::fractionalWidth(1), Dimension::absolute(kStartSectionTitle)}, "title", RectAlignment::Top)});
        return section;
    }

    std::shared_ptr<CollectionViewCell> cell(CollectionView &view, const IndexPath &path, const std::string &key) {
        const auto index = find(key);
        const auto run = [weak = std::weak_ptr(std::static_pointer_cast<AppPage>(view.delegate())), key](auto AppPage::*what) {
            return [weak, key, what] {
                if (const auto self = weak.lock())
                    if (const auto at = self->find(key)) (self.get()->*what)(*at);
            };
        };
        const auto fill = [&](auto cell, double points) {
            if (!index) return;
            const auto &item = items[*index];
            cell->show(item, item.isApp() ? icons_.app(item.entry.id, points, scaleOf(view)) : nullptr);
            cell->onMore = run(&AppPage::onMore);
            cell->setMore(showsMore(*index));
        };
        if (index && columnsOf(items[*index].section) > 1) {
            auto cell = view.dequeueReusableCell<TileCell>("tile", path);
            fill(cell, kTileIcon);
            return cell;
        }
        auto cell = view.dequeueReusableCell<RowCell>("row", path);
        fill(cell, kRowIcon);
        cell->onOpen = run(&AppPage::onOpen);
        return cell;
    }

    // Beside a row that is chosen, and on a tile only under the pointer
    bool showsMore(size_t index) const {
        return items[index].isApp() && (columnsOf(items[index].section) > 1 ? hovered_ == index : chosen == index);
    }

    void refresh() {
        placePill();
        for (const auto &path : grid->indexPathsForVisibleItems()) {
            const auto key = source_->itemIdentifierForIndexPath(path);
            const auto index = key ? find(*key) : std::nullopt;
            const auto cell = index ? grid->cellForItemAtIndexPath(path) : nullptr;
            if (const auto tile = std::dynamic_pointer_cast<TileCell>(cell)) tile->setMore(showsMore(*index));
            else if (const auto row = std::dynamic_pointer_cast<RowCell>(cell)) row->setMore(showsMore(*index));
        }
    }

    // No further than it takes
    void reveal(size_t index) {
        const auto frame = rect(index);
        const double top = frame.origin.y - kPageRoom, bottom = frame.origin.y + frame.size.height - grid->bounds().size.height;
        const double y = grid->contentOffset().y;
        if (y > top) scroll(top);
        else if (y < bottom) scroll(bottom);
    }

    bool canOpen(size_t index) const { return index < items.size() && (items[index].isApp() || items[index].section != Section::Found); }

    std::optional<size_t> indexAt(const IndexPath &path) const {
        const auto key = source_->itemIdentifierForIndexPath(path);
        const auto index = key ? find(*key) : std::nullopt;
        return index && canOpen(*index) ? index : std::nullopt;
    }
    std::optional<size_t> indexAt(ipr::Point point) const {
        const auto path = grid->indexPathForItemAtPoint(point);
        return path ? indexAt(*path) : std::nullopt;
    }

    bool shouldHighlightItemAtIndexPath(CollectionView &, const IndexPath &path) override { return indexAt(path).has_value(); }
    bool implementsPrimaryAction() const override { return true; }
    void performPrimaryActionForItemAtIndexPath(CollectionView &, const IndexPath &path) override {
        if (const auto index = indexAt(path)) onOpen(*index);
    }

    void secondaryClicked() {
        const auto point = secondary_->locationInView(grid);
        const auto index = point ? indexAt(*point) : std::nullopt;
        if (index && items[*index].isApp()) onOpenSmall(*index);
    }

    std::shared_ptr<PointerRegion> regionForRequest(
        PointerInteraction &, const PointerRegionRequest &request, const std::shared_ptr<PointerRegion> &
    ) override {
        const auto index = indexAt(request.location);
        // What moves under a still pointer does not take the selection from the keyboard
        const auto point = grid->convertPointToView(request.location, grid->window());
        const bool moved = point && filter_.moved(*point);
        if (!index) return {};
        if (moved && hovered_ != index) {
            hovered_ = index;
            elsewhere_ = false;
            choose(index, By::Pointer);
        }
        return PointerRegion::regionWithRect(rect(*index), items[*index].key);
    }
    void willExitRegion(PointerInteraction &, const std::shared_ptr<PointerRegion> &region, PointerInteractionAnimator &) override {
        if (!hovered_ || (*hovered_ < items.size() && items[*hovered_].key != region->identifier())) return;
        hovered_.reset();
        refresh();
    }

    void scrollViewDidScroll(ScrollView &) override { placePill(); }

    IconCache &icons_;
    std::shared_ptr<Source> source_;
    std::shared_ptr<LiquidLensView> pill_ = makePill();
    std::shared_ptr<TapGestureRecognizer> secondary_ = std::make_shared<TapGestureRecognizer>();
    std::map<std::string, size_t> index_;
    std::vector<StartGroup> groups_;
    HoverFilter filter_;
    std::optional<size_t> hovered_;
    bool elsewhere_ = false;
};

// The menu of the button behind a row's name. It comes out of a point, by the pointer and by the keyboard.
class MoreMenu final : public ContextMenuInteraction {
public:
    using ContextMenuInteraction::ContextMenuInteraction;
    bool open(const std::shared_ptr<ContextMenuConfiguration> &configuration) { return presentMenuForConfiguration(configuration); }
    ContextMenuInteractionAppearance menuAppearance() const override { return ContextMenuInteractionAppearance::Compact; }

protected:
    std::vector<detail::contextMenu::ClickInteractionDriverKind> interactionDrivers() const override { return {}; }
};

class MenuEnd final : public ContextMenuInteractionDelegate {
public:
    std::function<void()> onEnd;
    std::shared_ptr<ContextMenuConfiguration> configurationForMenuAtLocation(ContextMenuInteraction &, ipr::Point) override { return {}; }
    void willEnd(ContextMenuInteraction &, const ContextMenuConfiguration &) override {
        if (onEnd) onEnd();
    }
};

// The pin that stands for an app: a window class may name one too
std::optional<std::string> pinOf(const os_services::DesktopAppsService &apps, const std::string &id) {
    for (const auto &pin : apps.pinnedIds()) {
        const auto *app = apps.byId(pin);
        if (!app || app->noDisplay) app = apps.forWindowClass(pin);
        if (app && app->id == id) return pin;
    }
    return {};
}

std::vector<Item> pinned(const os_services::DesktopAppsService &apps) {
    std::vector<Item> items;
    std::unordered_set<std::string> seen;
    for (const auto &id : apps.pinnedIds()) {
        const auto *app = apps.byId(id);
        if (!app || app->noDisplay) app = apps.forWindowClass(id);
        if (app && !app->noDisplay && seen.insert(app->id).second) items.push_back(makeItem(Section::Pinned, appEntry(*app)));
    }
    return items;
}

std::vector<Item> search(std::string_view query, const os_services::DesktopAppsService *apps) {
    std::vector<Item> items;
    auto entries = startMenuResults(query, apps, kStartResults);
    if (entries.size() <= 1) items.push_back(makeItem(Section::Found, {.id = {}, .title = "일치하는 앱이 없습니다", .detail = {}, .icon = {}}));
    for (auto &entry : entries) {
        const bool agent = entry.kind == Entry::Kind::Agent;
        if (agent) entry.title = "에이전트에 질문하기";
        items.push_back(makeItem(agent ? Section::Agent : Section::Found, std::move(entry)));
    }
    return items;
}

} // namespace

struct StartMenuPanel::Impl {
    explicit Impl(ShellContext &context) : context_(context), icons_(context), light_(context.isLight()) {}
    ~Impl() { *alive_ = false; }

    enum class Shown { Pinned, All, Search };

    ShellContext &context_;
    IconCache icons_;
    bool light_, visible_ = false;
    Shown view_ = Shown::Pinned;
    bool all_ = false;    // the button at the top went to all apps
    bool picked_ = false; // the user chose an app, which stays chosen while more is typed
    unsigned generation_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
    std::string query_;
    std::vector<Entry> tasks_;
    Glass glass_;
    std::shared_ptr<View> body_, anchor_, wordsView_;
    std::shared_ptr<Label> heading_;
    std::shared_ptr<LinuxTextField> field_;
    std::shared_ptr<AppPage> page_;
    std::shared_ptr<PanelButton> turn_, clear_;
    std::vector<std::shared_ptr<PanelButton>> system_;
    struct Word {
        std::shared_ptr<PanelButton> button;
        std::function<void()> action;
    };
    std::vector<Word> words_;
    std::optional<size_t> word_;
    std::string wordsOf_;
    std::shared_ptr<MoreMenu> menu_;
    std::shared_ptr<MenuEnd> menuEnd_ = std::make_shared<MenuEnd>();
    // Made when the menu first opens, not before
    std::unique_ptr<PanelSurface> surface_;
    std::unique_ptr<wayland::Timer> deadline_;
    Connections connections_;
    uint64_t retiredFrames_ = 0;

    bool visible() const { return visible_ && surface_ && surface_->isPresented(); }
    bool searching() const { return view_ == Shown::Search; }

    // Above the start of the bar, wherever that is. The surface has room for the tallest sheet the screen does.
    wayland::LayerConfig placement() const {
        using namespace wayland;
        const auto *system = context_.services.system;
        const auto prefs = system ? system->barPrefs() : os_services::BarPrefs{};
        const double height = std::min(kMost, roomBesideBar(context_));
        auto config = besideBar(panels::startMenu({int32_t(kStartWidth), std::max(240, int32_t(height) / 2 * 2)}), prefs, BarEnd::Start);
        // Above the middle of the bar, where its button is, with room for the agent at its right
        if (prefs.edge != "left" && prefs.edge != "right") config.margins.left = startLeft(focusedOutput(context_).width);
        config.keyboard = KeyboardInteractivity::Exclusive;
        return config;
    }

    void initialize() {
        surface_ = std::make_unique<PanelSurface>(context_, placement(), [this](View &root) { build(root); }, std::nullopt);
        deadline_ = std::make_unique<wayland::Timer>(context_.app.loop(), [this] { hideNow(); });
        auto &host = surface_->host();
        host.setGlassProfile(glass_.sheet, kGlassProfile);
        host.setAdaptiveAppearance(true);
        // The compositor draws the cursor, and its real pointer drives every hover
        host.windowScene()->setPlatformPointerHovers(true);
        host.windowScene()->setDrawsPointer(false);
        host.windowScene()->setPointerLocked(false);
        host.setKeyHandler([this](const wayland::KeyInput &event) { return key(event); });
        surface_->setAppearance(light_);
        surface_->onHidden = surface_->onClosed = [this] {
            visible_ = false;
            if (deadline_) deadline_->stop();
            if (page_) {
                page_->reset();
                // A spinner of a menu nobody sees would keep the process awake
                page_->load({}, true);
            }
            std::unordered_set<std::string> keep;
            if (auto *apps = context_.services.apps) {
                keep.insert(apps->pinnedIds().begin(), apps->pinnedIds().end());
                apps->icons().trimImages();
            }
            icons_.pruneExcept(keep);
        };
        surface_->onIdle = [this] { teardown(); };
        if (auto *apps = context_.services.apps) {
            const auto refresh = [this] {
                icons_.clear();
                if (visible()) reload(true, true);
            };
            connections_.on(apps->changed, refresh);
            connections_.on(apps->iconThemeChanged, refresh);
        }
        if (auto *agent = context_.services.agent)
            connections_.on(agent->changed, [this] {
                if (visible() && updateTasks() && view_ == Shown::Pinned) reload(true, true);
            });
    }

    void build(View &root) {
        glass_ = makeGlass();
        root.addSubview(glass_.sheet);
        body_ = std::make_shared<View>(); // moves within the sheet on the way in and out
        glass_.body->addSubview(body_);

        heading_ = put(*body_, makeLabel(13, FontWeight::Semibold), {kStartPad, 25, 300, 18});
        turn_ = put(*body_, PanelButton::create({.title = "모든 앱", .symbol = {}}, [this] { turn(!all_); }), {});
        page_ = AppPage::create(icons_);
        body_->addSubview(page_->grid);
        page_->onOpen = [this](size_t index) { activate(index); };
        page_->onOpenSmall = [this](size_t index) { launch(page_->items[index].entry.id, os_services::LaunchMode::Floating); };
        page_->onMore = [this](size_t index) { openMenu(index); };
        page_->onChosen = [this](size_t index) { chosen(index); };

        field_ = makeField("앱 찾기");
        field_->setContentInsets({0, 14, 0, 38});
        field_->setOnChange([this](LinuxTextField &field) {
            if (visible() && query_ != field.displayText()) reload(false, false);
        });
        // The field commits the syllable being composed before it submits
        field_->setOnSubmit([this](LinuxTextField &) { submit(); });
        field_->setOnCancel([this](LinuxTextField &) { close(); });
        body_->addSubview(field_);
        clear_ = PanelButton::round("xmark", 26, 11, [this] { clearSearch(); }, PanelButton::Look::Plain);
        body_->addSubview(clear_);

        system_ = {
            PanelButton::round("gearshape.fill", kStartField, 14.5, [this] { handOff(context_.actions.openSettings); }),
            PanelButton::round("lock.fill", kStartField, 14.5, [this] {
                close();
                if (auto *system = context_.services.system) system->lockScreen();
            }),
            PanelButton::round("power", kStartField, 14.5, [this] {
                handOff([toggle = context_.actions.togglePanel] {
                    if (toggle) toggle(PanelId::SessionMenu);
                });
            }),
        };
        for (const auto &button : system_) body_->addSubview(button);

        wordsView_ = std::make_shared<View>();
        body_->addSubview(wordsView_);
        anchor_ = std::make_shared<View>();
        anchor_->setUserInteractionEnabled(false);
        body_->addSubview(anchor_);
        menu_ = std::make_shared<MoreMenu>(menuEnd_);
        anchor_->addInteraction(menu_);
        menuEnd_->onEnd = [this] {
            // The menu took the keyboard; the field gets it back when the menu let go
            if (surface_) surface_->post([this] {
                if (visible()) focusField();
            });
        };
    }

    void focusField() {
        field_->becomeFirstResponder();
        surface_->host().textInputStateDidChange();
    }

    bool updateTasks() {
        const auto *agent = context_.services.agent;
        auto rows = agent ? agentRows(agent->tasks(), wallClockMs()) : std::vector<Entry>{};
        if (rows == tasks_) return false;
        tasks_ = std::move(rows);
        return true;
    }

    // ---- What is on it ----

    double pageTop() const { return searching() ? kSearchTop : kStartPageTop; }

    // As tall as the pins and the work need. All apps and a search take the full height, and the field never moves.
    void layout() {
        const double room = surface_->config().size.height;
        double height = std::min(kStartHeight, room);
        if (view_ == Shown::Pinned) height = startHeight(page_->groups(), room);
        const bool below = surface_->config().anchors & wayland::AnchorBottom;
        const ipr::Rect sheet{0, below ? room - height : 0, kStartWidth, height};
        glass_.setFrame(sheet);
        body_->setBounds({0, 0, kStartWidth, height});
        body_->setCenter({kStartWidth / 2, height / 2});
        surface_->setInputRegion(std::vector<wayland::Rect>{{sheet.origin.x, sheet.origin.y, sheet.size.width, sheet.size.height}});

        heading_->setHidden(searching());
        heading_->setText(view_ == Shown::All ? "모든 앱" : "고정한 앱");
        turn_->setHidden(searching() || !hasPins());
        turn_->setTitle(std::string(view_ == Shown::All ? "고정한 앱" : "모든 앱"));
        const double width = turn_->fittingWidth();
        turn_->setFrame({kStartWidth - kStartPad - width, 20, width, 28});

        const double foot = height - kStartPad - kStartField;
        field_->setFrame({kStartPad, foot, kInner - 126, kStartField});
        clear_->setFrame({kStartPad + kInner - 126 - 30, foot + 4, 26, 26});
        clear_->setHidden(field_->displayText().empty());
        for (size_t i = 0; i < system_.size(); ++i)
            system_[i]->setFrame({kStartWidth - kStartPad - kStartField - 42 * double(2 - i), foot, kStartField, kStartField});

        const double words = words_.empty() ? 0 : wordsView_->bounds().size.height;
        const double top = pageTop() - kPageRoom;
        page_->grid->setFrame({0, top, kStartWidth, foot - (words > 0 ? words + 22 : 10) - top});
        wordsView_->setFrame({0, foot - words - 14, kStartWidth, words});
        page_->placePill();
    }

    // What the chosen app can do besides opening, right above the field
    void showWords(const std::string &id) {
        if (wordsOf_ == id) return;
        const bool hadWords = !words_.empty();
        wordsOf_ = id;
        word_.reset();
        for (const auto &word : words_) word.button->removeFromSuperview();
        words_.clear();
        const auto *apps = context_.services.apps;
        const auto *app = apps && !id.empty() ? apps->byId(id) : nullptr;
        double x = kStartPad;
        const auto add = [&](const std::string &title, std::function<void()> action) {
            const auto button = PanelButton::create({.title = title, .symbol = {}, .height = kWordHeight}, action);
            const double width = button->fittingWidth();
            if (x + width > kStartWidth - kStartPad) return; // the others are behind the row's button
            put(*wordsView_, button, {x, 0, width, kWordHeight});
            words_.push_back({button, std::move(action)});
            x += width + 8;
        };
        if (app) {
            add("작은 창으로 열기", [this, id] { launch(id, os_services::LaunchMode::Floating); });
            for (const auto &action : app->actions)
                add(action.name, [this, id, key = action.id] { launch(id, os_services::LaunchMode::Default, key); });
        }
        wordsView_->setBounds({0, 0, kStartWidth, words_.empty() ? 0 : kWordHeight});
        if (hadWords != !words_.empty()) layout();
    }

    void chosen(size_t index) {
        focusWord({});
        const bool app = index < page_->items.size() && page_->items[index].isApp();
        showWords(searching() && app ? page_->items[index].entry.id : std::string());
    }

    void focusWord(std::optional<size_t> word) {
        if (word_ == word) return;
        word_ = word;
        for (size_t i = 0; i < words_.size(); ++i) words_[i].button->setFocused(word_ == i);
        page_->setElsewhere(word_.has_value());
    }

    bool hasPins() const {
        const auto *apps = context_.services.apps;
        if (!apps) return false;
        for (const auto &id : apps->pinnedIds()) {
            const auto *app = apps->byId(id);
            if (!app || app->noDisplay) app = apps->forWindowClass(id);
            if (app && !app->noDisplay) return true;
        }
        return false;
    }

    std::vector<Item> content() const {
        const auto *apps = context_.services.apps;
        if (searching()) return search(query_, apps);
        std::vector<Item> items;
        if (view_ == Shown::Pinned) {
            if (apps) items = pinned(*apps);
            for (const auto &task : tasks_) items.push_back(makeItem(Section::Task, task));
        } else if (apps) {
            for (const auto *app : apps->apps()) items.push_back(makeItem(Section::All, appEntry(*app)));
        }
        return items;
    }

    // `keep` what was chosen when it is still there. `again` when the apps themselves changed.
    void reload(bool keep, bool again) {
        const auto was = page_->chosen && *page_->chosen < page_->items.size() ? page_->items[*page_->chosen].key : std::string();
        const double offset = page_->grid->contentOffset().y;
        query_ = field_->displayText();
        const auto next = !trimmed(query_).empty() ? Shown::Search : all_ || (!hasPins() && tasks_.empty()) ? Shown::All : Shown::Pinned;
        const bool turned = next != view_;
        if (turned) picked_ = false;
        view_ = next;
        focusWord({});
        page_->load(content(), again || turned);
        layout();
        const auto stays = keep || picked_ ? page_->find(was) : std::nullopt;
        if (!stays) picked_ = false;
        if (keep && !turned) page_->scroll(offset);
        else page_->scrollToTop();
        page_->choose(stays ? stays : start(), AppPage::By::Program);
    }

    // What Return opens before anything is chosen
    std::optional<size_t> start() const {
        for (size_t i = 0; i < page_->items.size(); ++i)
            if (page_->items[i].isApp() || page_->items[i].section == Section::Agent) return i;
        return {};
    }

    void turn(bool all) {
        all_ = all;
        reload(false, false);
        focusField();
    }

    void clearSearch() {
        field_->setText("");
        focusField();
        reload(false, false);
    }

    // ---- Coming and going ----

    void open(bool all) {
        if (!surface_) initialize();
        if (visible()) {
            field_->setText("");
            turn(all);
            return;
        }
        ++generation_;
        deadline_->stop();
        surface_->setConfig(placement());
        page_->reset();
        for (const auto &button : system_) button->settle();
        clear_->settle();
        turn_->settle();
        setFieldSymbol(*field_, surface_->displayScale());
        if (!field_->displayText().empty()) field_->setText("");
        updateTasks();
        visible_ = true;
        all_ = all;
        reload(false, true);
        const double away = surface_->config().anchors & wayland::AnchorBottom ? kRise : -kRise;
        if (!surface_->host().isShown())
            View::performWithoutAnimation([&] {
                glass_.sheet->setAlpha(0);
                body_->setTransform(ipr::Transform3D::translation(0, away));
            });
        surface_->present();
        focusField();
        ease(kEnter, [&] {
            glass_.sheet->setAlpha(1);
            body_->setTransform(ipr::Transform3D::identity);
        });
    }

    void close() {
        if (!visible()) return;
        visible_ = false;
        menu_->dismissMenu();
        // The keyboard and the pointer go at once, while the glass fades
        auto &host = surface_->host();
        if (const auto responder = host.contentWindow()->firstResponder()) responder->resignFirstResponder();
        auto config = surface_->config();
        config.keyboard = wayland::KeyboardInteractivity::None;
        host.surface().setLayerConfig(config);
        host.surface().setInputRegion(std::vector<wayland::Rect>{});
        const unsigned generation = ++generation_;
        deadline_->start(std::chrono::milliseconds(400)); // a sleeping screen sends no frames
        const double away = surface_->config().anchors & wayland::AnchorBottom ? kRise : -kRise;
        ease(
            kLeave,
            [&] {
                glass_.sheet->setAlpha(0);
                body_->setTransform(ipr::Transform3D::translation(0, away));
            },
            // Runs inside a frame, which is no time to take its surface away
            [this, generation, alive = std::weak_ptr(alive_)](bool) {
                if (const auto living = alive.lock(); !living || !*living || !surface_) return;
                surface_->post([this, generation] {
                    if (generation == generation_) hideNow();
                });
            }
        );
    }

    void teardown() {
        if (!surface_ || visible_) return;
        auto oldSurface = std::move(surface_);
        retiredFrames_ += oldSurface->host().surface().stats().presents;
        connections_.clear();
        if (deadline_) deadline_->stop();
        deadline_.reset();
        words_.clear();
        wordsOf_.clear();
        word_.reset();
        system_.clear();
        page_.reset();
        field_.reset();
        clear_.reset();
        turn_.reset();
        heading_.reset();
        anchor_.reset();
        wordsView_.reset();
        menu_.reset();
        body_.reset();
        glass_ = {};
        oldSurface.reset();
        ::malloc_trim(0);
    }

    void hideNow() {
        deadline_->stop();
        if (surface_ && !visible_) surface_->hideNow();
    }

    void handOff(std::function<void()> next) {
        if (!visible()) return;
        // Off the screen before another panel takes the keyboard and the glass, and outside of this event
        close();
        surface_->post([this, next = std::move(next)] {
            if (visible()) return;
            ++generation_;
            hideNow();
            if (next) next();
        });
    }

    // ---- What it does ----

    void ask() {
        handOff([open = context_.actions.openQuickAgent, prompt = std::string(trimmed(field_->displayText()))] {
            if (open) open(prompt);
        });
    }

    void launch(const std::string &id, os_services::LaunchMode mode = os_services::LaunchMode::Default, const std::string &action = {}) {
        auto *apps = context_.services.apps;
        const auto *app = apps ? apps->byId(id) : nullptr;
        if (!visible() || !app) return;
        close();
        if (action.empty()) apps->launch(*app, mode);
        else apps->launchAction(*app, action);
    }

    void activate(size_t index) {
        if (index >= page_->items.size()) return;
        const auto item = page_->items[index];
        if (item.section == Section::Agent) ask();
        else if (item.section == Section::Task)
            handOff([open = context_.actions.openAgentHub, id = item.entry.id] {
                if (open) open(id);
            });
        else if (item.isApp()) launch(item.entry.id);
    }

    void submit() {
        if (word_ && *word_ < words_.size()) {
            const auto action = words_[*word_].action;
            action();
        } else if (page_->chosen) {
            activate(*page_->chosen);
        }
    }

    void togglePin(const std::string &id) {
        auto *apps = context_.services.apps;
        if (!apps || !apps->byId(id)) return;
        if (const auto pin = pinOf(*apps, id)) apps->unpin(*pin);
        else apps->pin(id);
        // After the menu is through with the row it came from
        surface_->post([this] {
            if (visible()) reload(true, true);
        });
    }

    void openMenu(size_t index) {
        const auto *apps = context_.services.apps;
        if (!apps || index >= page_->items.size() || !page_->items[index].isApp()) return;
        const auto id = page_->items[index].entry.id;
        const auto *app = apps->byId(id);
        if (!app) return;
        const bool pinned = pinOf(*apps, id).has_value();
        std::vector<std::shared_ptr<MenuElement>> actions{
            Action::create(pinned ? "고정 해제" : "고정", symbol(pinned ? "pin.slash" : "pin", 16), "pin", [this, id](Action &) { togglePin(id); }),
            Action::create("작은 창으로 열기", symbol("macwindow", 16), "floating", [this, id](Action &) { launch(id, os_services::LaunchMode::Floating); }),
        };
        for (const auto &action : app->actions)
            actions.push_back(Action::create(action.name, nullptr, action.id, [this, id, key = action.id](Action &) {
                launch(id, os_services::LaunchMode::Default, key);
            }));
        // Below the button that opens it
        const auto frame = page_->rect(index);
        const bool tile = columnsOf(page_->items[index].section) > 1;
        const double y = pageTop() - kPageRoom + frame.origin.y - page_->grid->contentOffset().y + (tile ? 24 : 36);
        anchor_->setFrame({frame.origin.x + frame.size.width - (tile ? 12 : 22), y, 1, 1});
        menu_->open(ContextMenuConfiguration::create(id, [actions = std::move(actions)](const auto &) { return Menu::create(actions); }));
    }

    bool key(const wayland::KeyInput &event) {
        if (!visible() || !event.pressed) return false;
        const auto code = event.keysym;
        if (menu_->presentedMenuView()) return false; // it has the keyboard
        const bool shift = event.modifiers & wayland::ModifierShift;
        if (code == XKB_KEY_Menu || (code == XKB_KEY_F10 && shift)) {
            if (page_->chosen && !word_) openMenu(*page_->chosen);
            return true;
        }
        if (event.modifiers & (wayland::ModifierAlt | wayland::ModifierLogo | wayland::ModifierControl)) return false;
        if (code == XKB_KEY_Return || code == XKB_KEY_KP_Enter) {
            if (!shift) return false;
            ask();
            return true;
        }
        if (code == XKB_KEY_slash && field_->displayText().empty()) {
            focusField();
            return true;
        }
        if (code == XKB_KEY_Tab || code == XKB_KEY_ISO_Left_Tab) {
            tab(shift || code == XKB_KEY_ISO_Left_Tab);
            return true;
        }
        const bool up = code == XKB_KEY_Up || code == XKB_KEY_KP_Up, down = code == XKB_KEY_Down || code == XKB_KEY_KP_Down;
        const bool left = code == XKB_KEY_Left || code == XKB_KEY_KP_Left, right = code == XKB_KEY_Right || code == XKB_KEY_KP_Right;
        if (!up && !down && !left && !right) return false;
        if (word_ && (left || right)) {
            focusWord(left ? (*word_ > 0 ? *word_ - 1 : 0) : std::min(*word_ + 1, words_.size() - 1));
            return true;
        }
        if ((left || right) && !field_->displayText().empty()) return false;
        move(up ? Direction::Up : down ? Direction::Down : left ? Direction::Left : Direction::Right);
        return true;
    }

    void move(Direction direction) {
        const size_t count = page_->items.size();
        if (!page_->chosen || !count) return;
        auto next = gridStep(page_->groups(), *page_->chosen, direction);
        if (searching()) {
            // Around, and past the sentence that nothing was found
            if (!next) next = direction == Direction::Up ? count - 1 : 0;
            if (page_->items[*next].section == Section::Found && !page_->items[*next].isApp()) next = count - 1;
            picked_ = true;
        }
        if (next) page_->choose(next, AppPage::By::Keyboard);
    }

    // Between the pinned apps and all of them; while searching between what was found, its actions and the agent
    void tab(bool back) {
        const auto keyboard = AppPage::By::Keyboard;
        if (!searching()) {
            if (hasPins()) turn(!all_);
            return;
        }
        const auto agent = page_->first(Section::Agent);
        const bool atAgent = page_->chosen == agent && !word_;
        if (atAgent) {
            page_->choose(start(), keyboard);
            if (back && !words_.empty()) focusWord(0);
        } else if (!word_ != back && !words_.empty() && !(back && !word_)) {
            focusWord(0);
        } else if (back && word_) {
            page_->choose(page_->chosen, keyboard);
        } else {
            page_->choose(agent, keyboard);
        }
    }
};

StartMenuPanel::StartMenuPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
StartMenuPanel::~StartMenuPanel() = default;

void StartMenuPanel::open(bool allApps) {
    if (impl_) impl_->open(allApps);
}

void StartMenuPanel::toggle(bool allApps) {
    if (isVisible() && !allApps) close();
    else open(allApps);
}

void StartMenuPanel::close() {
    if (impl_) impl_->close();
}

void StartMenuPanel::toggle() { toggle(false); }

void StartMenuPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->light_ = lightMode;
    if (impl_->surface_) impl_->surface_->setAppearance(lightMode);
}

void StartMenuPanel::setVisible(bool visible) {
    if (visible) open();
    else close();
}

bool StartMenuPanel::isVisible() const { return impl_ && impl_->visible(); }

void StartMenuPanel::shutdown() { impl_.reset(); }

uiui::LinuxHost *StartMenuPanel::host() const {
    return impl_ && impl_->surface_ ? &impl_->surface_->host() : nullptr;
}
uint64_t StartMenuPanel::retiredFrames() const { return impl_ ? impl_->retiredFrames_ : 0; }

} // namespace os_shell
