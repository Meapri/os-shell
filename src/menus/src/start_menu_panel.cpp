#include "os_shell/menus/start_menu_panel.hpp"

#include "kit.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include <pwd.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace os_shell {

using namespace uiui;
using namespace menus;
namespace wl = uiui::wayland;

namespace {
constexpr wl::Size kSize{640, 620};
constexpr double kRadius = 24;
constexpr double kInset = 24;
// Tiles reach a little further out than text, so their contents line up with it
constexpr double kBodyX = 14;
constexpr double kBodyWidth = kSize.width - 2 * kBodyX;
constexpr double kFooterY = 566;

constexpr int kColumns = 6;
constexpr size_t kPinned = 18;
constexpr double kTileWidth = kBodyWidth / kColumns;
constexpr double kTileHeight = 82;
constexpr double kGridY = 138;
constexpr double kIcon = 40;

constexpr size_t kRecent = 6;
constexpr double kRecentTitleY = kGridY + 3 * kTileHeight + 8;
constexpr double kRecentY = kRecentTitleY + 26;
constexpr double kRecentHeight = 44;

constexpr size_t kResults = 24;
constexpr double kRowHeight = 46;
constexpr double kResultsY = 102;
constexpr double kAgentHeight = 50;
constexpr double kAgentY = kFooterY - 10 - kAgentHeight;

std::string userName() {
    if (const char *name = std::getenv("USER"); name && *name) return name;
    const passwd *entry = getpwuid(getuid());
    return entry ? entry->pw_name : "사용자";
}
} // namespace

struct StartMenuPanel::Impl {
    enum class Mode { Pinned, All, Search };

    // An app in a grid. Its icon is drawn when it first comes into view.
    struct AppTile {
        std::shared_ptr<Tile> tile = Tile::create(14);
        std::shared_ptr<IconView> icon = IconView::create();
        std::shared_ptr<Label> name = makeLabel(11.5, FontWeight::Medium, ink::primary(), TextAlignment::Center);
        Entry entry;
        bool hasIcon = false;

        AppTile() {
            tile->addSubview(icon);
            tile->addSubview(name);
            icon->setFrame({(kTileWidth - kIcon) / 2, 7, kIcon, kIcon});
            name->setNumberOfLines(2);
        }
        void show(Entry next) {
            if (entry == next && !name->text().empty()) return;
            hasIcon = hasIcon && entry.id == next.id;
            entry = std::move(next);
            name->setText(entry.title);
            placeTop(*name, {4, 50, kTileWidth - 8, 30});
        }
    };

    struct RecentTile {
        std::shared_ptr<Tile> tile = Tile::create(12);
        std::shared_ptr<IconView> icon = IconView::create();
        std::shared_ptr<Label> title = makeLabel(13, FontWeight::Medium, ink::primary());
        std::shared_ptr<Label> detail = makeLabel(11, FontWeight::Regular, ink::muted());

        RecentTile() {
            constexpr double width = kBodyWidth / 2;
            for (const auto &view : std::initializer_list<std::shared_ptr<View>>{icon, title, detail})
                tile->addSubview(view);
            icon->setFrame({10, (kRecentHeight - 28) / 2, 28, 28});
            title->setFrame({48, 5, width - 58, 18});
            detail->setFrame({48, 23, width - 58, 15});
        }
    };

    // Follows the all-apps list while it scrolls.
    struct ScrollWatcher final : ScrollViewDelegate {
        std::function<void()> didScroll;
        void scrollViewDidScroll(ScrollView &) override { didScroll(); }
    };

    ShellContext &context;
    IconCache icons;
    std::unique_ptr<PanelSurface> surface;
    Connections connections;
    std::optional<bool> appearanceOverride;

    Mode mode = Mode::Pinned;
    bool allApps = false;
    std::string category = "all";
    std::string query;
    // What the keyboard can reach, in order
    std::vector<Entry> entries;
    size_t pinnedCount = 0;
    size_t selected = 0;
    HoverFilter hover;

    std::shared_ptr<LinuxTextField> field;
    std::shared_ptr<Label> heading;
    std::shared_ptr<Tile> modeButton;
    std::shared_ptr<View> pills, pinnedPage, searchPage;
    std::vector<std::pair<std::string, std::shared_ptr<Tile>>> pillTiles;
    std::vector<std::unique_ptr<AppTile>> pinnedTiles, allTiles;
    std::vector<std::unique_ptr<RecentTile>> recentTiles;
    std::shared_ptr<Label> recentHeading, recentHint, noResults;
    std::shared_ptr<ScrollView> allScroll, resultScroll;
    std::shared_ptr<ScrollWatcher> watcher;
    std::vector<std::unique_ptr<ResultRow>> rows;
    std::unique_ptr<ResultRow> agentRow;

    explicit Impl(ShellContext &shell) : context(shell), icons(shell, 48) {
        if (auto *apps = context.services.apps) {
            const auto refresh = [this] {
                icons.clear();
                for (auto *tiles : {&pinnedTiles, &allTiles})
                    for (auto &tile : *tiles) tile->hasIcon = false;
                if (surface && surface->isPresented()) rebuild();
            };
            connections.on(apps->changed, refresh);
            connections.on(apps->iconThemeChanged, refresh);
        }
        if (auto *agent = context.services.agent) {
            connections.on(agent->changed, [this] {
                if (surface && surface->isPresented() && mode == Mode::Pinned) rebuild();
            });
        }
    }

    void ensureSurface() {
        if (surface) return;
        watcher = std::make_shared<ScrollWatcher>();
        auto config = wl::panels::startMenu(kSize);
        config.keyboard = wl::KeyboardInteractivity::Exclusive;
        std::shared_ptr<VisualEffectView> glass;
        surface = std::make_unique<PanelSurface>(context, config, [&](View &root) { glass = build(root); });
        surface->host().setGlassProfile(glass, wl::GlassProfile::Regular);
        surface->host().setKeyHandler([this](const wl::KeyInput &key) { return handleKey(key); });
        surface->onHidden = [this] { releaseTransient(); };
        if (appearanceOverride) surface->setAppearance(*appearanceOverride);
    }

    void releaseTransient() {
        std::unordered_set<std::string> keep;
        keep.reserve(pinnedCount);
        for (size_t i = 0; i < std::min(pinnedCount, pinnedTiles.size()); ++i) {
            if (!pinnedTiles[i]->entry.icon.empty()) keep.insert(pinnedTiles[i]->entry.icon);
        }
        icons.pruneExcept(keep);
        for (const auto &tile : allTiles) tile->tile->removeFromSuperview();
        allTiles.clear();
        for (const auto &row : rows) row->icon().show(nullptr, "");
    }

    // ---- Views ----

    template <typename V> static std::shared_ptr<V> add(View &parent, std::shared_ptr<V> view, ipr::Rect frame) {
        view->setFrame(frame);
        parent.addSubview(view);
        return view;
    }

    std::shared_ptr<VisualEffectView> build(View &root) {
        auto glass = add(root, makeGlass(kRadius), {0, 0, double(kSize.width), double(kSize.height)});
        View &card = *glass->contentView();

        add(card, makeFill(ink::subtle(), 21), {kInset, 18, kSize.width - 2 * kInset, 42});
        field = add(card, makeField("앱, 파일 검색 또는 에이전트에게 질문...", 15, 15),
                    {kInset, 18, kSize.width - 2 * kInset, 42});
        field->setOnChange([this](LinuxTextField &) { queryChanged(); });

        heading = add(card, makeLabel(15, FontWeight::Semibold, ink::primary()), {kInset, 70, 300, 28});
        modeButton = add(card, Tile::create(14, {ink::subtle(), ink::hover(), ink::pressed()}), {0, 70, 88, 28});
        modeButton->onClick = [this](bool) { showAllApps(!allApps); };
        pills = add(card, std::make_shared<View>(), {kInset, 104, kSize.width - 2 * kInset, 28});

        buildPinned(card);
        allScroll = add(card, std::make_shared<ScrollView>(), {kBodyX, kGridY, kBodyWidth, kFooterY - 8 - kGridY});
        allScroll->setShowsHorizontalScrollIndicator(false);
        watcher->didScroll = [this] { drawVisibleIcons(); };
        allScroll->setDelegate(watcher);
        buildSearch(card);
        buildFooter(card);
        return glass;
    }

    void buildPinned(View &card) {
        pinnedPage = add(card, std::make_shared<View>(), {kBodyX, 0, kBodyWidth, kFooterY});
        for (size_t i = 0; i < kPinned; ++i) {
            pinnedTiles.push_back(std::make_unique<AppTile>());
            add(*pinnedPage, pinnedTiles.back()->tile, gridFrame(i, kGridY));
            wire(*pinnedTiles.back()->tile, i);
        }
        recentHeading = add(*pinnedPage, makeLabel(13, FontWeight::Semibold, ink::primary()),
                            {kInset - kBodyX, kRecentTitleY, 300, 24});
        recentHeading->setText("최근 항목 · 에이전트 작업");
        recentHint = add(*pinnedPage, makeLabel(12.5, FontWeight::Regular, ink::muted()),
                         {kInset - kBodyX, kRecentY + 4, 560, 20});
        recentHint->setText("최근에 연 앱과 에이전트 작업이 여기에 표시돼요");
        for (size_t i = 0; i < kRecent; ++i) {
            recentTiles.push_back(std::make_unique<RecentTile>());
            add(*pinnedPage, recentTiles.back()->tile,
                {double(i % 2) * kBodyWidth / 2, kRecentY + double(i / 2) * kRecentHeight, kBodyWidth / 2, kRecentHeight});
        }
    }

    void buildSearch(View &card) {
        searchPage = add(card, std::make_shared<View>(), {kBodyX, 0, kBodyWidth, kFooterY});
        resultScroll = add(*searchPage, std::make_shared<ScrollView>(),
                           {0, kResultsY, kBodyWidth, kAgentY - 8 - kResultsY});
        resultScroll->setShowsHorizontalScrollIndicator(false);
        noResults = add(*searchPage, makeLabel(14, FontWeight::Medium, ink::muted(), TextAlignment::Center),
                        {0, kResultsY + 150, kBodyWidth, 24});
        noResults->setText("일치하는 앱이 없어요. Enter로 에이전트에게 물어보세요");
        agentRow = std::make_unique<ResultRow>(kBodyWidth, kAgentHeight);
        agentRow->tile()->setColors({ink::subtle(), ink::hover(), ink::pressed()});
        agentRow->icon().showSymbol("sparkles", 14, ink::white(), ink::accent());
        add(*searchPage, agentRow->tile(), {0, kAgentY, kBodyWidth, kAgentHeight});
    }

    void buildFooter(View &card) {
        add(card, makeFill(ink::hairline()), {kInset, kFooterY, kSize.width - 2 * kInset, 1});
        auto avatar = add(card, IconView::create(), {kInset, kFooterY + 12, 30, 30});
        avatar->showSymbol("person.fill", 14, ink::secondary(), ink::hover());
        auto name = add(card, makeLabel(13.5, FontWeight::Medium, ink::primary()), {kInset + 40, kFooterY + 12, 300, 30});
        name->setText(userName());
        const auto button = [&](const char *symbolName, double right, std::function<void()> action) {
            auto tile = add(card, Tile::button(symbolName, 17, 36), {kSize.width - right - 36, kFooterY + 9, 36, 36});
            tile->onClick = [this, action = std::move(action)](bool) {
                if (!surface->isPresented()) return;
                surface->dismiss();
                action();
            };
        };
        button("power", kInset - 6, [this] {
            if (context.actions.togglePanel) context.actions.togglePanel(PanelId::SessionMenu);
        });
        button("gearshape", kInset - 6 + 40, [this] {
            if (context.actions.openSettings) context.actions.openSettings();
        });
    }

    static ipr::Rect gridFrame(size_t index, double top) {
        return {double(index % kColumns) * kTileWidth, top + double(index / kColumns) * kTileHeight, kTileWidth, kTileHeight};
    }

    void wire(Tile &tile, size_t index) {
        tile.onClick = [this, index](bool secondary) { activate(index, secondary); };
        tile.onHover = [this, index](std::optional<ipr::Point> point) {
            if (point && hover.moved(*point)) select(index, false);
        };
    }

    // ---- Content ----

    void rebuild() {
        auto *apps = context.services.apps;
        mode = !trimmed(query).empty() ? Mode::Search : allApps ? Mode::All : Mode::Pinned;
        entries.clear();
        pinnedCount = 0;
        pinnedPage->setHidden(mode != Mode::Pinned);
        allScroll->setHidden(mode != Mode::All);
        searchPage->setHidden(mode != Mode::Search);
        pills->setHidden(mode == Mode::Search);
        modeButton->setHidden(mode == Mode::Search);
        heading->setText(mode == Mode::Search ? "검색 결과" : mode == Mode::All ? "모든 앱" : "고정됨");
        modeButton->setTitle(allApps ? "‹ 고정됨" : "모든 앱 ›", 12, FontWeight::Medium, ink::primary());
        const double buttonWidth = modeButton->titleWidth() + 26;
        modeButton->setFrame({kSize.width - kInset - buttonWidth, 70, buttonWidth, 28});
        if (mode == Mode::Search) {
            entries = startMenuResults(query, apps, kResults);
            showResults();
        } else {
            const auto categories = apps ? apps->categories() : std::vector<os_services::AppCategory>{};
            // An uninstalled app can take its category with it
            const auto active = std::ranges::find(categories, category, &os_services::AppCategory::id);
            if (active == categories.end()) category = "all";
            showPills(categories);
            if (mode == Mode::All) {
                if (!categories.empty())
                    for (const auto *app : (active == categories.end() ? categories.front() : *active).apps)
                        entries.push_back(appEntry(*app));
                showAll();
            } else {
                showPinned();
            }
        }
        selected = std::min(selected, entries.empty() ? 0 : entries.size() - 1);
        mark();
    }

    void showPills(const std::vector<os_services::AppCategory> &categories) {
        const bool same = std::ranges::equal(categories, pillTiles, {}, &os_services::AppCategory::id,
                                             &decltype(pillTiles)::value_type::first);
        if (!same) {
            for (const auto &[id, tile] : pillTiles) tile->removeFromSuperview();
            pillTiles.clear();
            for (const auto &item : categories) {
                auto tile = Tile::create(14);
                tile->onClick = [this, id = item.id](bool) { showCategory(id); };
                pills->addSubview(tile);
                pillTiles.emplace_back(item.id, tile);
            }
        }
        double x = 0;
        for (size_t i = 0; i < pillTiles.size(); ++i) {
            const auto &[id, tile] = pillTiles[i];
            const bool active = id == category;
            tile->setTitle(categories[i].label, 12, active ? FontWeight::Semibold : FontWeight::Medium,
                           active ? ink::white() : ink::secondary());
            tile->setColors(active ? Tile::Colors{ink::accent(), ink::accentHover(), ink::accentHover()}
                                   : Tile::Colors{ink::subtle(), ink::hover(), ink::pressed()});
            const double width = tile->titleWidth() + 24;
            tile->setFrame({x, 0, width, 28});
            x += width + 6;
        }
    }

    void showPinned() {
        auto *apps = context.services.apps;
        if (apps)
            for (const auto *app : apps->pinned(kPinned)) entries.push_back(appEntry(*app));
        pinnedCount = entries.size();
        for (size_t i = 0; i < pinnedTiles.size(); ++i) {
            auto &tile = *pinnedTiles[i];
            tile.tile->setHidden(i >= pinnedCount);
            if (i < pinnedCount) {
                tile.show(entries[i]);
                drawIcon(tile);
            }
        }
        static const std::vector<os_services::AgentTask> none;
        const auto recent = recentEntries(
            apps, context.services.agent ? context.services.agent->tasks() : none, kRecent, wallClockMs()
        );
        recentHint->setHidden(!recent.empty());
        for (size_t i = 0; i < recentTiles.size(); ++i) {
            auto &tile = *recentTiles[i];
            tile.tile->setHidden(i >= recent.size());
            if (i >= recent.size()) continue;
            wire(*tile.tile, pinnedCount + i);
            tile.title->setText(recent[i].title);
            tile.detail->setText(recent[i].detail);
            showIcon(*tile.icon, recent[i]);
            entries.push_back(recent[i]);
        }
    }

    void showAll() {
        while (allTiles.size() < entries.size()) {
            const size_t index = allTiles.size();
            allTiles.push_back(std::make_unique<AppTile>());
            add(*allScroll, allTiles.back()->tile, gridFrame(index, 0));
            wire(*allTiles.back()->tile, index);
        }
        for (size_t i = 0; i < allTiles.size(); ++i) {
            allTiles[i]->tile->setHidden(i >= entries.size());
            if (i < entries.size()) allTiles[i]->show(entries[i]);
        }
        const double height = std::ceil(double(entries.size()) / kColumns) * kTileHeight;
        allScroll->setContentSize({kBodyWidth, height});
        drawVisibleIcons();
    }

    void showResults() {
        const size_t count = entries.empty() ? 0 : entries.size() - 1;
        while (rows.size() < count) {
            const size_t index = rows.size();
            rows.push_back(std::make_unique<ResultRow>(kBodyWidth, kRowHeight));
            add(*resultScroll, rows.back()->tile(), {0, double(index) * kRowHeight, kBodyWidth, kRowHeight});
            wire(*rows.back()->tile(), index);
        }
        for (size_t i = 0; i < rows.size(); ++i) {
            rows[i]->tile()->setHidden(i >= count);
            if (i >= count) continue;
            rows[i]->setTexts(entries[i].title, entries[i].detail);
            showIcon(rows[i]->icon(), entries[i]);
        }
        resultScroll->setContentSize({kBodyWidth, double(count) * kRowHeight});
        noResults->setHidden(count > 0);
        if (!entries.empty()) {
            agentRow->setTexts(entries.back().title, "");
            wire(*agentRow->tile(), count);
        }
    }

    void showIcon(IconView &view, const Entry &entry) {
        if (entry.kind == Entry::Kind::Task) {
            view.showSymbol("sparkles", 14, entry.running ? ink::white() : ink::secondary(),
                            entry.running ? ink::accent() : ink::hover());
        } else {
            view.show(icons.app(entry.icon, 28, surface->displayScale()), entry.title);
        }
    }

    void drawIcon(AppTile &tile) {
        if (tile.hasIcon) return;
        tile.hasIcon = true;
        tile.icon->show(icons.app(tile.entry.icon, kIcon, surface->displayScale()), tile.entry.title);
    }

    void drawVisibleIcons() {
        if (mode != Mode::All) return;
        const double top = allScroll->contentOffset().y;
        const auto first = size_t(std::max(0.0, std::floor(top / kTileHeight))) * kColumns;
        const auto last = size_t(std::max(0.0, std::ceil((top + allScroll->bounds().size.height) / kTileHeight) + 1)) * kColumns;
        for (size_t i = first; i < std::min(last, entries.size()); ++i) drawIcon(*allTiles[i]);
    }

    // ---- State ----

    void open(bool all) {
        ensureSurface();
        allApps = all;
        category = "all";
        resetSelection();
        if (!surface->isPresented()) {
            query.clear();
            field->setText({});
            hover.reset();
            auto config = wl::panels::startMenu(kSize);
            config.keyboard = wl::KeyboardInteractivity::Exclusive;
            if (auto *system = context.services.system) config = besideBar(config, system->barPrefs(), true);
            surface->setConfig(config);
            surface->present();
        }
        rebuild();
        field->becomeFirstResponder();
        surface->host().textInputStateDidChange();
    }

    void showAllApps(bool all) {
        allApps = all;
        category = "all";
        resetSelection();
        rebuild();
        field->becomeFirstResponder();
    }

    void showCategory(const std::string &id) {
        category = id;
        allApps = allApps || id != "all";
        resetSelection();
        rebuild();
        field->becomeFirstResponder();
    }

    void queryChanged() {
        if (!surface->isPresented() || query == field->displayText()) return;
        query = field->displayText();
        resetSelection();
        rebuild();
    }

    void resetSelection() {
        selected = 0;
        allScroll->setContentOffset({0, 0});
        resultScroll->setContentOffset({0, 0});
    }

    void mark() {
        const auto each = [&](auto &tiles, size_t offset, bool on) {
            for (size_t i = 0; i < tiles.size(); ++i) tiles[i]->tile->setMarked(on && offset + i == selected);
        };
        each(pinnedTiles, 0, mode == Mode::Pinned);
        each(recentTiles, pinnedCount, mode == Mode::Pinned);
        each(allTiles, 0, mode == Mode::All);
        const bool search = mode == Mode::Search;
        for (size_t i = 0; i < rows.size(); ++i) {
            rows[i]->tile()->setMarked(search && i == selected);
            rows[i]->setHint(search && i == selected ? "↵ 열기" : "");
        }
        const bool agent = search && selected + 1 == entries.size();
        agentRow->tile()->setMarked(agent);
        agentRow->setHint(agent ? "↵ 보내기" : "⇧↵");
    }

    void select(size_t index, bool scrolls = true) {
        if (index >= entries.size()) return;
        selected = index;
        mark();
        if (!scrolls) return;
        if (mode == Mode::All) reveal(*allScroll, gridFrame(index, 0));
        else if (mode == Mode::Search && index + 1 < entries.size())
            reveal(*resultScroll, {0, double(index) * kRowHeight, kBodyWidth, kRowHeight});
    }

    void moveRow(int delta) {
        const int count = int(entries.size());
        if (count == 0) return;
        const int at = int(selected), pins = int(pinnedCount);
        if (mode == Mode::Search) {
            select(size_t((at + delta + count) % count));
        } else if (mode == Mode::All) {
            const int next = at + delta * kColumns;
            if (next >= 0 && next < count) select(size_t(next));
            else if (delta > 0 && at / kColumns < (count - 1) / kColumns) select(size_t(count - 1));
        } else if (at < pins) {
            // Six columns of pinned apps above two of recent items
            const int next = at + delta * kColumns, lastRow = (pins - 1) / kColumns;
            if (next < 0) return;
            if (next < pins) select(size_t(next));
            else if (at / kColumns < lastRow) select(size_t(pins - 1));
            else if (count > pins) select(size_t(std::min(count - 1, pins + (at % kColumns) / (kColumns / 2))));
        } else {
            const int next = at - pins + delta * 2;
            if (next >= 0) select(size_t(std::min(count - 1, pins + next)));
            else if (pins > 0)
                select(size_t(std::min(pins - 1, (pins - 1) / kColumns * kColumns + (at - pins) % 2 * (kColumns / 2))));
        }
    }

    // From the pinned apps through the categories and back
    void moveCategory(int delta) {
        const int count = int(pillTiles.size());
        if (count == 0) return;
        int at = 0;
        for (int i = 0; allApps && i < count; ++i)
            if (pillTiles[size_t(i)].first == category) at = i + 1;
        const int next = (at + delta + count + 1) % (count + 1);
        allApps = next > 0;
        category = next > 0 ? pillTiles[size_t(next - 1)].first : "all";
        resetSelection();
        rebuild();
    }

    bool handleKey(const wl::KeyInput &key) {
        if (!key.pressed || !surface->isPresented()) return false;
        const bool shift = key.modifiers & wl::ModifierShift;
        if (key.modifiers & (wl::ModifierControl | wl::ModifierAlt | wl::ModifierLogo)) return false;
        const bool browsing = field->displayText().empty();
        switch (key.keysym) {
            case XKB_KEY_Escape: surface->dismiss(); return true;
            case XKB_KEY_Down: moveRow(1); return true;
            case XKB_KEY_Up: moveRow(-1); return true;
            case XKB_KEY_Left:
            case XKB_KEY_Right: {
                // With text they belong to the caret
                if (!browsing) return false;
                const bool forward = key.keysym == XKB_KEY_Right;
                if (forward || selected > 0) select(forward ? selected + 1 : selected - 1);
                return true;
            }
            case XKB_KEY_Tab:
            case XKB_KEY_ISO_Left_Tab: {
                const int delta = shift || key.keysym == XKB_KEY_ISO_Left_Tab ? -1 : 1;
                if (browsing) moveCategory(delta);
                else moveRow(delta);
                return true;
            }
            case XKB_KEY_Return:
            case XKB_KEY_KP_Enter:
                if (key.repeats) return true;
                queryChanged(); // the last syllable may not have been reported yet
                if (shift && mode == Mode::Search) askAgent();
                else activate(selected, false);
                return true;
            default: return false;
        }
    }

    // ---- Actions ----

    void activate(size_t index, bool floating) {
        if (!surface->isPresented() || index >= entries.size()) return;
        const Entry entry = entries[index];
        if (entry.kind == Entry::Kind::Agent) {
            askAgent();
        } else if (entry.kind == Entry::Kind::Task) {
            surface->dismiss();
            if (context.actions.openAgentHub) context.actions.openAgentHub(entry.id);
        } else {
            surface->dismiss();
            auto *apps = context.services.apps;
            const auto *app = apps ? apps->byId(entry.id) : nullptr;
            if (app) apps->launch(*app, floating ? os_services::LaunchMode::Floating : os_services::LaunchMode::Default);
        }
    }

    void askAgent() {
        const std::string prompt(trimmed(query));
        surface->dismiss();
        if (context.actions.openQuickAgent) context.actions.openQuickAgent(prompt);
    }
};

StartMenuPanel::StartMenuPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
StartMenuPanel::~StartMenuPanel() = default;

void StartMenuPanel::open(bool allApps) {
    if (impl_) impl_->open(allApps);
}
void StartMenuPanel::close() {
    if (impl_ && impl_->surface) impl_->surface->dismiss();
}
void StartMenuPanel::toggle() { toggle(false); }
void StartMenuPanel::toggle(bool allApps) {
    if (isVisible() && allApps == impl_->allApps) close();
    else if (isVisible() && !allApps) close();
    else open(allApps);
}
void StartMenuPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->appearanceOverride = lightMode;
    if (impl_->surface) impl_->surface->setAppearance(lightMode);
}
void StartMenuPanel::setVisible(bool visible) {
    if (visible != isVisible()) visible ? open() : close();
}
bool StartMenuPanel::isVisible() const { return impl_ && impl_->surface && impl_->surface->isPresented(); }
void StartMenuPanel::shutdown() { impl_.reset(); }
LinuxHost *StartMenuPanel::host() const { return impl_ && impl_->surface ? &impl_->surface->host() : nullptr; }

} // namespace os_shell
