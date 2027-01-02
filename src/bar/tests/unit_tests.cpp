// What needs neither a compositor nor a GPU: the bar's decisions and the image bridge.
#include "check.hpp"
#include "os_shell/bar/bar_model.hpp"
#include "ui.hpp"

#include <cmath>
#include <set>

using namespace os_shell::bar;
using os_services::HyprWindow;
using os_services::MenuItem;

namespace {
std::tm at(int hour, int minute, int second) {
    std::tm t{};
    t.tm_year = 126;
    t.tm_mon = 11;
    t.tm_mday = 30;
    t.tm_wday = 3;
    t.tm_hour = hour;
    t.tm_min = minute;
    t.tm_sec = second;
    return t;
}
HyprWindow window(std::string address, std::string appClass, int workspace = 1, int history = 5) {
    HyprWindow w;
    w.address = std::move(address);
    w.appClass = std::move(appClass);
    w.title = w.appClass + " title";
    w.workspaceId = workspace;
    w.workspaceName = std::to_string(workspace);
    w.focusHistoryId = history;
    return w;
}
HyprWindow parked(std::string address, std::string appClass) {
    HyprWindow w = window(std::move(address), std::move(appClass), -98, 0);
    w.workspaceName = "special:bubble";
    return w;
}
MenuItem item(int id, std::string label) {
    MenuItem i;
    i.id = id;
    i.label = std::move(label);
    return i;
}
MenuItem separator() {
    MenuItem i;
    i.separator = true;
    return i;
}
std::optional<AppRef> lookup(std::string_view name) {
    if (name == "firefox" || name == "Navigator") {
        return AppRef{"firefox", "Firefox"};
    }
    if (name == "kitty") {
        return AppRef{"kitty", "kitty"};
    }
    return std::nullopt;
}
constexpr SizeD kScreen{1280, 800};
} // namespace

TEST(clock_wakes_on_the_minute) {
    using namespace std::chrono_literals;
    CHECK(untilNextMinute(at(9, 0, 0), 0) == 60s);
    CHECK(untilNextMinute(at(9, 0, 59), 0) == 1s);
    CHECK(untilNextMinute(at(9, 0, 30), 250'000'000) == 29'750ms);
    CHECK(untilNextMinute(at(9, 0, 59), 999'999'999) >= 1ns);
    CHECK(untilNextMinute(at(9, 0, 60), 0) > 0ns); // a leap second
    // From anywhere within a minute, the timer lands on the next one
    for (int second = 0; second < 60; ++second) {
        CHECK(untilNextMinute(at(1, 2, second), 500'000'000) + std::chrono::seconds(second) + 500ms == 60s);
    }
}

TEST(clock_text) {
    CHECK_EQ(clockTime(at(0, 5, 0)), "오전 12:05");
    CHECK_EQ(clockTime(at(9, 41, 0)), "오전 9:41");
    CHECK_EQ(clockTime(at(12, 0, 0)), "오후 12:00");
    CHECK_EQ(clockTime(at(23, 59, 0)), "오후 11:59");
    CHECK_EQ(clockDate(at(0, 0, 0)), "12월 30일 (수)");
}

TEST(geometry_of_all_edges) {
    for (const BarEdge edge : {BarEdge::Bottom, BarEdge::Top, BarEdge::Left, BarEdge::Right}) {
        const auto g = barGeometry(edge, true, kScreen);
        CHECK_EQ(g.vertical, edge == BarEdge::Left || edge == BarEdge::Right);
        CHECK_EQ(g.thickness, 40);
        CHECK_EQ(g.length(), g.vertical ? 800 - 16.0 : 1280 - 16.0);
        // Where the bar is on the screen
        const RectD bar{g.surfaceOrigin.x + g.bar.x, g.surfaceOrigin.y + g.bar.y, g.bar.width, g.bar.height};
        CHECK_EQ(edge == BarEdge::Bottom  ? 800 - bar.bottom()
                 : edge == BarEdge::Top   ? bar.y
                 : edge == BarEdge::Left  ? bar.x
                                          : 1280 - bar.right(), 8.0);
        CHECK_EQ(g.vertical ? bar.y : bar.x, 8.0);
        // A pointer thrown at the edge is on the bar
        const RectD input{g.surfaceOrigin.x + g.input.x, g.surfaceOrigin.y + g.input.y, g.input.width, g.input.height};
        CHECK_EQ(edge == BarEdge::Bottom  ? 800 - input.bottom()
                 : edge == BarEdge::Top   ? input.y
                 : edge == BarEdge::Left  ? input.x
                                          : 1280 - input.right(), 0.0);
        // Hidden, nothing of it is left on the screen
        const auto away = g.hiddenOffset();
        const RectD gone{bar.x + away.x, bar.y + away.y, bar.width, bar.height};
        CHECK(gone.y >= 800 || gone.bottom() <= 0 || gone.right() <= 0 || gone.x >= 1280);
    }
    CHECK(parseEdge("top") == BarEdge::Top);
    CHECK(parseEdge("left") == BarEdge::Left);
    CHECK(parseEdge("right") == BarEdge::Right);
    CHECK(parseEdge("bottom") == BarEdge::Bottom);
    CHECK(parseEdge("nonsense") == BarEdge::Bottom);
}

TEST(reserved_insets) {
    for (const BarEdge edge : {BarEdge::Bottom, BarEdge::Top, BarEdge::Left, BarEdge::Right}) {
        const auto hides = barGeometry(edge, true, kScreen);
        CHECK_EQ(hides.reserved.left + hides.reserved.top + hides.reserved.right + hides.reserved.bottom, 0);
        CHECK_EQ(hides.exclusiveZone, -1);
        const auto stays = barGeometry(edge, false, kScreen);
        constexpr int depth = 48;
        CHECK_EQ(barDepth(stays.vertical), depth);
        CHECK_EQ(stays.exclusiveZone, depth);
        CHECK_EQ(stays.reserved.bottom, edge == BarEdge::Bottom ? depth : 0);
        CHECK_EQ(stays.reserved.top, edge == BarEdge::Top ? depth : 0);
        CHECK_EQ(stays.reserved.left, edge == BarEdge::Left ? depth : 0);
        CHECK_EQ(stays.reserved.right, edge == BarEdge::Right ? depth : 0);
    }
    const auto bottom = sensorGeometry(BarEdge::Bottom, kScreen), left = sensorGeometry(BarEdge::Left, kScreen);
    CHECK_EQ(bottom.height, 4);
    CHECK_EQ(left.width, 4);
    CHECK_EQ(bottom.width, 1280);
    CHECK_EQ(left.height, 800);
}

TEST(auto_hide) {
    VisibilityInputs in;
    CHECK(barShouldShow(in)); // an empty desktop
    in.workspaceHasWindows = true;
    CHECK(!barShouldShow(in));
    for (bool VisibilityInputs::*keeps : {&VisibilityInputs::popupOpen, &VisibilityInputs::pointerOnBar, &VisibilityInputs::grace}) {
        auto held = in;
        held.*keeps = true;
        CHECK(barShouldShow(held));
        held.enabled = false;
        CHECK(!barShouldShow(held));
    }
    in.autoHide = false;
    CHECK(barShouldShow(in));

    // Intellihide: bar stays visible when windows stay clear of it, ducks when one overlaps or maximizes
    HyprWindow clearWin;
    clearWin.x = 150; clearWin.y = 80; clearWin.width = 972; clearWin.height = 640; // bottom = 720 < 748
    CHECK(!windowTouchesBar(clearWin, BarEdge::Bottom, {0, 0}, kScreen));
    CHECK(!windowTouchesBar(clearWin, BarEdge::Top, {0, 0}, kScreen));
    CHECK(!windowTouchesBar(clearWin, BarEdge::Left, {0, 0}, kScreen));
    CHECK(!windowTouchesBar(clearWin, BarEdge::Right, {0, 0}, kScreen));

    HyprWindow lowWin = clearWin;
    lowWin.height = 680; // bottom = 760 > 748
    CHECK(windowTouchesBar(lowWin, BarEdge::Bottom, {0, 0}, kScreen));
    CHECK(!windowTouchesBar(lowWin, BarEdge::Top, {0, 0}, kScreen));

    HyprWindow maxWin = clearWin;
    maxWin.maximized = true;
    CHECK(windowTouchesBar(maxWin, BarEdge::Bottom, {0, 0}, kScreen));

    // Multi-monitor origin offset
    HyprWindow secondMon = lowWin;
    secondMon.x += 1280;
    CHECK(windowTouchesBar(secondMon, BarEdge::Bottom, {1280, 0}, kScreen));
    CHECK(!windowTouchesBar(secondMon, BarEdge::Bottom, {0, 0}, kScreen));
}

TEST(windows_group_by_app) {
    const std::vector<AppRef> pins{{"firefox", "Firefox"}, {"nautilus", "Files"}, {"firefox", "Firefox"}};
    const std::vector<HyprWindow> windows{
        window("a", "firefox", 1, 3), window("b", "kitty", 2, 0), window("c", "Navigator", 3, 1),
        window("d", "unknown", 1, 4), window("e", "unknown", 2, 2), window("f", "kitty", 91, 6),
    };
    const auto groups = groupApps(pins, windows, "b", lookup);
    REQUIRE(groups.size() == 4);
    CHECK_EQ(groups[0].key, "firefox"); // both classes, under the pin
    CHECK_EQ(groups[0].windows.size(), 2u);
    CHECK_EQ(groups[0].primaryWindow, "c"); // used last
    CHECK(groups[0].pinned && !groups[0].focused());
    CHECK(!groups[1].running());
    CHECK_EQ(groups[2].key, "kitty"); // the one on the Agent Space does not count
    CHECK_EQ(groups[2].windows.size(), 1u);
    CHECK_EQ(groups[2].focusedWindow, "b");
    CHECK_EQ(groups[3].key, "class:unknown");
    CHECK_EQ(groups[3].windows.size(), 2u);
    CHECK_EQ(groups[3].primaryWindow, "e");
    std::set<std::string> keys;
    for (const auto &group : groups) {
        CHECK(keys.insert(group.key).second);
    }
    CHECK(groups == groupApps(pins, windows, "b", lookup));
}

TEST(parked_windows) {
    const std::vector<HyprWindow> windows{parked("p", "firefox"), parked("q", "kitty"), window("a", "firefox", 1, 7)};
    const auto groups = groupApps({{"firefox", "Firefox"}}, windows, "", lookup);
    REQUIRE(groups.size() == 2); // minimized apps stay in the bar, pinned or not
    CHECK_EQ(groups[0].windows.size(), 2u);
    CHECK_EQ(groups[0].primaryWindow, "a"); // the parked one only without others
    CHECK_EQ(groups[1].primaryWindow, "q");
    const auto stale = groupApps({}, windows, "q", lookup); // Hyprland may still call it the active one
    CHECK(!stale[1].focused() && clickApp(stale[1], windows) == (AppClick{AppClick::Kind::Focus, "q"}));
}

TEST(clicking_an_app) {
    const std::vector<HyprWindow> windows{window("a", "firefox"), window("b", "firefox"), parked("p", "firefox")};
    const auto click = [&](std::string_view active, std::vector<HyprWindow> all) {
        return clickApp(groupApps({{"firefox", "Firefox"}}, all, active, lookup)[0], all);
    };
    CHECK(click("", {}) == (AppClick{AppClick::Kind::Launch, {}}));
    CHECK(click("", {windows[0]}) == (AppClick{AppClick::Kind::Focus, "a"}));
    CHECK(click("a", {windows[0]}) == (AppClick{AppClick::Kind::Park, "a"}));
    CHECK(click("a", windows) == (AppClick{AppClick::Kind::Focus, "b"}));
    CHECK(click("b", windows) == (AppClick{AppClick::Kind::Focus, "a"})); // around, past the parked one
    CHECK(click("a", {windows[0], windows[2]}) == (AppClick{AppClick::Kind::Focus, "p"}));
}

// Hyprland moves a window that comes forward to the end of its list. Its tile must not jump along.
TEST(tiles_keep_their_place) {
    const auto keys = [](const std::vector<AppGroup> &groups) {
        std::string all;
        for (const auto &group : groups) all += group.key.substr(group.key.find(':') + 1) + " ";
        return all;
    };
    const std::vector<AppRef> pins{{"firefox", "Firefox"}};
    const auto a = window("a", "one"), b = window("b", "two"), c = window("c", "three"), a2 = window("a2", "one");
    auto shown = groupApps(pins, {a, b, c, a2}, "c", lookup);
    keepOrder(shown, {});
    CHECK_EQ(keys(shown), "firefox one two three ");

    const std::vector<HyprWindow> raised{b, c, a2, a};
    auto next = groupApps(pins, raised, "a", lookup);
    CHECK(keys(next) != keys(shown)); // or there is nothing to keep
    keepOrder(next, shown);
    CHECK_EQ(keys(next), "firefox one two three ");
    CHECK(next[1].windows == (std::vector<std::string>{"a", "a2"})); // the menu lists them, and clicks walk through them
    CHECK(next[1].focusedWindow == "a" && next[1].primaryWindow == "a");
    CHECK(clickApp(next[1], raised) == (AppClick{AppClick::Kind::Focus, "a2"}));
    CHECK(groupApps(pins, raised, "a", lookup) != shown);

    // One goes, one comes, one gets a pin: the others stay in their order, and what is new is last
    auto later = groupApps({{"firefox", "Firefox"}, {"kitty", "kitty"}}, {window("d", "four"), c, window("k", "kitty"), a}, "", lookup);
    keepOrder(later, next);
    CHECK_EQ(keys(later), "firefox kitty one three four ");
}

TEST(pins_follow_the_start_menu) {
    const check::TempDir dir;
    os_services::DesktopAppsService::Options options;
    options.applicationDirs = {dir.path + "/applications"};
    options.locale = "C";
    options.historyPath = dir.path + "/history.json";
    options.pinnedPath = dir.path + "/pinned.json";
    for (const std::string id : {"ant", "bee", "cat"}) {
        dir.write("applications/" + id + ".desktop", "[Desktop Entry]\nType=Application\nName=" + id + "\nExec=" + id + "\n");
    }
    os_services::DesktopAppsService apps(options);
    apps.rescan();
    REQUIRE(apps.apps().size() == 3);
    const auto ids = [&](PinnedApps &pins, size_t limit) {
        std::string all;
        for (const auto &app : pins.read(apps, limit)) all += app.id + " ";
        return all;
    };
    PinnedApps pins;
    // Nothing chosen: what was launched comes first, and a launch says nothing
    apps.remember("cat");
    CHECK_EQ(ids(pins, 1), "cat ");
    apps.remember("bee");
    apps.remember("bee");
    CHECK_EQ(ids(pins, 1), "bee ");
    // A pin says nothing either
    apps.setPinnedIds({"ant"});
    CHECK_EQ(ids(pins, 8), "ant ");
    apps.pin("cat");
    CHECK_EQ(ids(pins, 8), "ant cat ");
    apps.unpin("ant");
    CHECK_EQ(ids(pins, 8), "cat ");
    // What did not change is not read again, until somebody says that the apps did
    std::filesystem::remove(dir.path + "/applications/cat.desktop");
    apps.rescan();
    CHECK_EQ(ids(pins, 8), "cat ");
    pins.forget();
    CHECK_EQ(ids(pins, 8), "");
}

TEST(the_bar_keeps_pins_it_does_not_show) {
    using Ids = std::vector<std::string>;
    const Ids all{"a", "b", "c", "d", "e"}, shown{"a", "b", "c"}; // of a bar with room for three
    CHECK(changePins(shown, all, "b", false, 3) == (Ids{"a", "c", "d", "e"}));
    CHECK(changePins(shown, all, "x", true, 3) == (Ids{"a", "b", "x", "c", "d", "e"})); // where the bar shows it
    CHECK(changePins(shown, all, "e", true, 3) == (Ids{"a", "b", "e", "c", "d"}));      // a pin of the Start menu comes to the bar
    CHECK(changePins({"a"}, {"a", "gone"}, "x", true, 3) == (Ids{"a", "x", "gone"}));
    CHECK(changePins({}, {}, "x", true, 3) == (Ids{"x"}));
    CHECK(changePins({"x"}, {"x"}, "x", false, 3).empty());
    CHECK(changePins(shown, {}, "c", false, 3) == (Ids{"a", "b"})); // nothing was chosen so far: what the bar shows is now
}

TEST(tiles_share_the_room) {
    auto fit = fitTiles(440, 8, 44, 34);
    CHECK(fit.slot == 44 && fit.visible == 8 && !fit.overflow);
    fit = fitTiles(300, 8, 44, 34);
    CHECK(fit.slot == 37 && fit.visible == 8 && !fit.overflow);
    fit = fitTiles(200, 8, 44, 34);
    CHECK(fit.slot == 34 && fit.visible == 4 && fit.overflow);
    CHECK(fitTiles(10, 3, 44, 34).visible == 0);
    CHECK(fitTiles(100, 0, 44, 34).visible == 0);
    for (int room = 0; room < 600; room += 7) {
        const auto any = fitTiles(room, 9, 44, 34);
        CHECK(double(any.visible + any.overflow) * any.slot <= room);
    }
}

TEST(preview_stays_in_one_surface) {
    for (const auto edge : {BarEdge::Bottom, BarEdge::Top, BarEdge::Left, BarEdge::Right}) {
        const bool rail = edge == BarEdge::Left || edge == BarEdge::Right;
        const auto bar = barGeometry(edge, false, kScreen);
        const auto icon = [&](double at) {
            const double x = bar.surfaceOrigin.x + bar.bar.x, y = bar.surfaceOrigin.y + bar.bar.y;
            return rail ? RectD{x, at, bar.bar.width, 36} : RectD{at, y, 36, bar.bar.height};
        };
        std::optional<RectD> surface;
        for (const double at : {10., 300., 620., 750., 1230.}) {
            if (rail && at > 760) continue;
            for (size_t count = 1; count <= 14; ++count) {
                const auto anchor = icon(at);
                const auto layout = previewLayout(edge, anchor, count, kScreen);
                // The same for every app and any number of windows, or the surface would be configured anew
                if (!surface) surface = layout.surface;
                CHECK(layout.surface == *surface);
                const auto &glass = layout.glass;
                CHECK(glass.x >= 0 && glass.y >= 0);
                CHECK(glass.right() <= layout.surface.width && glass.bottom() <= layout.surface.height);
                const double from = rail ? glass.y : glass.x, to = rail ? glass.bottom() : glass.right();
                CHECK(from >= kEndMargin && to <= (rail ? kScreen.height : kScreen.width) - kEndMargin);
                // The input has the glass and the whole gap to the bar, and nothing beside them
                const auto &input = layout.input;
                CHECK(rail ? input.y == glass.y && input.height == glass.height : input.x == glass.x && input.width == glass.width);
                CHECK(rail ? input.width == glass.width + kGap : input.height == glass.height + kGap);
                const double touches = edge == BarEdge::Bottom ? layout.surface.y + input.bottom() - anchor.y
                                       : edge == BarEdge::Top  ? layout.surface.y + input.y - anchor.bottom()
                                       : edge == BarEdge::Left ? layout.surface.x + input.x - anchor.right()
                                                               : layout.surface.x + input.right() - anchor.x;
                CHECK(touches == 0);
                CHECK(layout.cardWidth >= kPreviewNarrowest && layout.cardWidth <= kPreviewCardWidth);
                const auto last = previewCard(layout, edge, count - 1);
                CHECK(last.right() + kPreviewPad <= layout.content.width && last.bottom() + kPreviewPad <= layout.content.height);
                CHECK(layout.scrolls == (layout.content.width > glass.width + .5 || layout.content.height > glass.height + .5));
            }
        }
    }
    CHECK(!previewLayout(BarEdge::Bottom, {620, 752, 36, 40}, 8, kScreen).scrolls); // narrower first
    CHECK(previewLayout(BarEdge::Bottom, {620, 752, 36, 40}, 9, kScreen).scrolls);
}

TEST(a_pointer_on_its_way_to_the_preview) {
    const RectD wide{226, 588, 838, 156}; // four windows, above the icon at 639
    const auto bottom = [&](PointD from, PointD to) { return headsFor(BarEdge::Bottom, from, to, wide); };
    CHECK(bottom({639, 772}, {639, 765}));  // straight up
    CHECK(bottom({639, 772}, {665, 760}));  // to the outer cards
    CHECK(bottom({639, 772}, {613, 760}));
    CHECK(!bottom({639, 772}, {665, 772})); // along the bar
    CHECK(!bottom({639, 772}, {665, 769})); // the same by a less steady hand
    CHECK(!bottom({639, 772}, {641, 780})); // away
    CHECK(!bottom({639, 772}, {639, 772})); // nowhere
    CHECK(!bottom({1150, 772}, {1170, 760})); // up, but past it
    CHECK(!bottom({639, 560}, {639, 540}));   // on the far side already
    // The same on the other edges
    CHECK(headsFor(BarEdge::Top, {639, 28}, {665, 40}, {226, 56, 838, 156}));
    CHECK(!headsFor(BarEdge::Top, {639, 28}, {639, 20}, {226, 56, 838, 156}));
    CHECK(headsFor(BarEdge::Left, {28, 400}, {40, 420}, {56, 100, 214, 606}));
    CHECK(headsFor(BarEdge::Right, {1252, 400}, {1240, 420}, {1010, 100, 214, 606}));
    CHECK(!headsFor(BarEdge::Right, {1252, 400}, {1252, 420}, {1010, 100, 214, 606}));
}

TEST(menu_tree) {
    MenuItem root;
    root.children = {separator(), item(1, "Open"), separator(), separator(), item(2, "Hidden"), item(3, "Sync"), item(4, "More"), separator()};
    root.children[4].visible = false;
    root.children[5].toggle = MenuItem::Toggle::Check;
    root.children[5].checked = true;
    root.children[6].children = {item(40, "Deep"), item(41, "Off")};
    root.children[6].children[1].enabled = false;

    const auto rows = menuRows(root);
    REQUIRE(rows.size() == 4); // Open, one line, Sync, More
    CHECK_EQ(rows[0].id, 1);
    CHECK(rows[1].kind == MenuRow::Kind::Separator);
    CHECK(rows[2].checked);
    CHECK(rows[3].submenu && !rows[2].submenu);
    CHECK_EQ(menuHeight(rows), 3 * 30 + 10.0);

    const auto *level = menuLevel(root, {4});
    REQUIRE(level != nullptr);
    const auto deep = menuRows(*level, "More");
    REQUIRE(deep.size() == 3);
    CHECK(deep[0].kind == MenuRow::Kind::Back && deep[0].label == "More");
    CHECK(!deep[2].selectable());
    CHECK(menuLevel(root, {}) == &root);
    CHECK(menuLevel(root, {99}) == nullptr);
    CHECK(menuLevel(root, {4, 99}) == nullptr);

    CHECK_EQ(stepMenuRow(rows, -1, 1), 0);
    CHECK_EQ(stepMenuRow(rows, 0, 1), 2); // over the line
    CHECK_EQ(stepMenuRow(rows, 3, 1), 0);
    CHECK_EQ(stepMenuRow(rows, -1, -1), 3);
    CHECK_EQ(stepMenuRow(deep, 1, 1), 0);
    CHECK_EQ(stepMenuRow({}, -1, 1), -1);
}

TEST(menus_tell_what_changed) {
    MenuItem root;
    root.children = {item(1, "Open"), item(2, "More")};
    root.children[1].children = {item(20, "Deep")};
    CHECK(sameMenu(root, root));
    const auto differs = [&](auto change) {
        MenuItem other = root;
        change(other);
        return !sameMenu(root, other) && !sameMenu(other, root);
    };
    CHECK(differs([](MenuItem &m) { m.children[0].label = "Close"; }));
    CHECK(differs([](MenuItem &m) { m.children[0].enabled = false; }));
    CHECK(differs([](MenuItem &m) { m.children[0].visible = false; }));
    CHECK(differs([](MenuItem &m) { m.children[0].checked = true; }));
    CHECK(differs([](MenuItem &m) { m.children[0].toggle = MenuItem::Toggle::Radio; }));
    CHECK(differs([](MenuItem &m) { m.children[0].iconName = "x"; }));
    CHECK(differs([](MenuItem &m) { m.children[1].children[0].label = "Deeper"; }));
    CHECK(differs([](MenuItem &m) { m.children.pop_back(); }));
    CHECK(differs([](MenuItem &m) { m.children[0].icon = std::make_shared<os_services::RgbaImage>(); }));
    // An app sends its pictures anew with every answer
    auto picture = std::make_shared<os_services::RgbaImage>();
    picture->width = picture->height = 1;
    picture->pixels = {1, 2, 3, 4};
    MenuItem first = root, second = root;
    first.children[0].icon = picture;
    second.children[0].icon = std::make_shared<os_services::RgbaImage>(*picture);
    CHECK(sameMenu(first, second));
}

// An app that says its menu changed whenever somebody asks for it
TEST(menus_are_not_asked_for_without_end) {
    using namespace std::chrono_literals;
    MenuRefresh refresh;
    MenuRefresh::Clock::time_point now{100s};
    const auto end = now + 10s;
    CHECK(refresh.changed(now) == MenuRefresh::Clock::duration::zero()); // the first time at once
    CHECK(!refresh.changed(now)); // while it is being asked
    int asked = 0;
    for (; now < end; ++asked) {
        refresh.answered(now, false);
        const auto wait = refresh.changed(now + 1ms);
        REQUIRE(wait.has_value());
        CHECK(*wait <= MenuRefresh::kLongest);
        now += 1ms + *wait;
    }
    CHECK(asked > 2 && asked < 12);
    refresh.answered(now, true); // news: as quick as at first
    const auto wait = refresh.changed(now);
    CHECK(wait == MenuRefresh::kShortest);
    refresh.answered(now, true);
    CHECK(refresh.changed(now + 1min) == MenuRefresh::Clock::duration::zero());
}

TEST(popups_stay_on_screen) {
    const SizeD size{200, 300};
    CHECK(popupOrigin(BarEdge::Bottom, {600, 752, 36, 40}, size, kScreen) == (PointD{518, 444}));
    CHECK(popupOrigin(BarEdge::Top, {600, 8, 36, 40}, size, kScreen) == (PointD{518, 56}));
    CHECK(popupOrigin(BarEdge::Left, {8, 380, 40, 36}, size, kScreen) == (PointD{56, 248}));
    CHECK(popupOrigin(BarEdge::Right, {1232, 380, 40, 36}, size, kScreen) == (PointD{1024, 248}));
    for (const BarEdge edge : {BarEdge::Bottom, BarEdge::Top, BarEdge::Left, BarEdge::Right}) {
        for (double x = 0; x < 1280; x += 160) {
            for (double y = 0; y < 800; y += 100) {
                const auto at = popupOrigin(edge, {x, y, 30, 30}, size, kScreen);
                CHECK(at.x >= 8 && at.y >= 8 && at.x + 200 <= 1272 && at.y + 300 <= 792);
            }
        }
    }
}

TEST(menus_open_from_the_pointer) {
    const SizeD size{216, 250};
    CHECK(menuOrigin({300, 200}, size, kScreen) == (PointD{300, 200}));
    CHECK(menuOrigin({1200, 200}, size, kScreen) == (PointD{984, 200}));
    CHECK(menuOrigin({300, 700}, size, kScreen) == (PointD{300, 450}));
    CHECK(menuOrigin({2, 2}, size, kScreen) == (PointD{8, 8}));
    CHECK(menuOrigin({1279, 799}, size, kScreen) == (PointD{1056, 542}));
}

TEST(popups_stay_off_the_bar) {
    for (const BarEdge edge : {BarEdge::Bottom, BarEdge::Top, BarEdge::Left, BarEdge::Right}) {
        for (const bool autoHide : {true, false}) {
            const auto g = barGeometry(edge, autoHide, kScreen);
            const RectD bar{g.surfaceOrigin.x + g.bar.x, g.surfaceOrigin.y + g.bar.y, g.bar.width, g.bar.height};
            // Tiles and tray icons are as deep as the bar. The tallest menu there is: MenuPopup::rebuild.
            for (const double along : {0.0, 300.0, g.length() - 40}) {
                for (const SizeD size : {SizeD{184, 90}, SizeD{340, 800 - 2 * kEdgeMargin - 80}}) {
                    const RectD tile = g.vertical ? RectD{bar.x, bar.y + along, bar.width, 40} : RectD{bar.x + along, bar.y, 40, bar.height};
                    const auto at = popupOrigin(edge, tile, size, kScreen);
                    CHECK_EQ(edge == BarEdge::Bottom  ? bar.y - (at.y + size.height)
                             : edge == BarEdge::Top   ? at.y - bar.bottom()
                             : edge == BarEdge::Left  ? at.x - bar.right()
                                                      : bar.x - (at.x + size.width), 8.0);
                }
            }
        }
    }
}

// Every tile along every edge of the 1280x800 screen, with the sizes MenuPopup gives a menu
TEST(menus_fit_beside_every_edge) {
    for (const BarEdge edge : {BarEdge::Bottom, BarEdge::Top, BarEdge::Left, BarEdge::Right}) {
        const auto g = barGeometry(edge, false, kScreen);
        const RectD bar{g.surfaceOrigin.x + g.bar.x, g.surfaceOrigin.y + g.bar.y, g.bar.width, g.bar.height};
        const double beside = barDepth(g.vertical) + kGap + kEndMargin, along = 2 * kEndMargin;
        const double tallest = kScreen.height - (g.vertical ? along : beside);
        for (const SizeD size : {SizeD{184, 42}, SizeD{296, 400}, SizeD{296, tallest}}) {
            for (double at = 0; at <= g.length() - 30; at += 2) {
                const RectD tile = g.vertical ? RectD{bar.x, bar.y + at, bar.width, 30} : RectD{bar.x + at, bar.y, 30, bar.height};
                const auto origin = popupOrigin(edge, tile, size, kScreen);
                const RectD menu{origin.x, origin.y, size.width, size.height};
                const bool inside = menu.x >= 8 && menu.y >= 8 && menu.right() <= 1272 && menu.bottom() <= 792;
                const bool clear = menu.right() <= bar.x || menu.x >= bar.right() || menu.bottom() <= bar.y || menu.y >= bar.bottom();
                CHECK(inside && clear);
            }
        }
    }
}

TEST(ring) {
    CHECK(ringAction(ringSector(0, -100)) == RingAction::Maximize);
    CHECK(ringAction(ringSector(100, 0)) == RingAction::SnapRight);
    CHECK(ringAction(ringSector(0, 100)) == RingAction::AskAgent);
    CHECK(ringAction(ringSector(-100, 0)) == RingAction::SnapLeft);
    CHECK_EQ(ringSector(0, 10), -1);
    CHECK_EQ(ringSector(0, 400), -1);
    std::set<RingAction> all;
    for (int sector = 0; sector < kRingSectors; ++sector) {
        all.insert(ringAction(sector));
        CHECK_EQ(ringSector(ringAction(sector)), sector);
        const double turn = sector * 2 * 3.14159265358979 / kRingSectors;
        CHECK_EQ(ringSector(std::sin(turn) * 100, -std::cos(turn) * 100), sector);
    }
    CHECK_EQ(all.size(), 8u);
    CHECK(ringAction(turnRing(-1, Arrow::Left)) == RingAction::SnapLeft);
    CHECK_EQ(turnRing(0, Arrow::Right), 1);
    CHECK_EQ(turnRing(1, Arrow::Right), 2);
    CHECK_EQ(turnRing(0, Arrow::Left), 7);
    CHECK_EQ(turnRing(0, Arrow::Down), 4);
    for (const PointD at : {PointD{0, 0}, PointD{1280, 800}, PointD{0, 800}, PointD{640, 400}}) {
        const auto center = ringCenter(at, kScreen);
        CHECK(center.x >= 142 && center.y >= 142 && center.x <= 1138 && center.y <= 658);
    }
    CHECK(ringCenter({}, kScreen) == (PointD{640, 400}));
    // The glass keeps kGap to its neighbors, and all of it lies where the pointer reaches it
    CHECK(std::abs(2 * kRingItemRadius * std::sin(3.14159265358979 / kRingSectors) - kRingItem - kGap) < 0.1);
    CHECK(kRingItemRadius + kRingItem / 2 <= kRingRadius && kRingItemRadius - kRingItem / 2 - kRingHub >= kGap);
    // UiUi compares boxes, not circles: where the hub's touches another there is no compositor glass under it
    CHECK(kRingItemRadius * std::sin(3.14159265358979 / 4) - kRingItem / 2 - 1 >= kRingHub);
    CHECK(ringActionNeedsWindow(RingAction::Close) && !ringActionNeedsWindow(RingAction::AskAgent));
}

TEST(overview_grid) {
    const SizeD room{1180, 560};
    for (size_t count : {1, 2, 3, 5, 8, 12, 40}) {
        const auto fit = fitGrid(count, room, 0.6, 44, 16);
        CHECK(fit.columns >= 1 && size_t(fit.columns * fit.rows) >= count);
        CHECK(fit.scrolls == (fit.height > room.height));
        RectD last{};
        for (size_t index = 0; index < count; ++index) {
            const auto tile = gridTile(fit, index, count, room, 16);
            CHECK(tile.x >= 0 && tile.right() <= room.width + 0.5);
            CHECK(index == 0 || tile.x >= last.right() + 16 || tile.y >= last.bottom() + 16);
            last = tile;
        }
    }
    CHECK_EQ(fitGrid(0, room, 0.6, 44, 16).rows, 0);

    const std::vector<HyprWindow> windows{parked("p", "x"), window("b", "x", 3), window("a", "x", 1), window("c", "x", 3)};
    const auto all = overviewWindows(windows, true, 1);
    REQUIRE(all.size() == 4);
    CHECK_EQ(all[0]->address, "a");
    CHECK_EQ(all[1]->address, "b");
    CHECK_EQ(all[3]->address, "p");
    CHECK_EQ(overviewWindows(windows, false, 3).size(), 2u);
    CHECK_EQ(workspaceBadge(windows[0]), "버블");
    CHECK_EQ(workspaceBadge(windows[1]), "공간 3");
    CHECK_EQ(workspaceBadge(window("z", "x", 92)), "에이전트 3");
}

TEST(window_state) {
    os_services::HyprMonitor monitor;
    monitor.width = 1920;
    monitor.height = 1200;
    monitor.scale = 1.5;
    auto w = window("a", "x");
    CHECK_EQ(stateBadge(w, &monitor), "");
    w.floating = true;
    w.x = 200, w.y = 100, w.width = 700, w.height = 500;
    CHECK_EQ(stateBadge(w, &monitor), "플로팅");
    CHECK_EQ(stateBadge(w, nullptr), "플로팅");
    w.x = 8, w.y = 8, w.width = 628, w.height = 784;
    CHECK_EQ(stateBadge(w, &monitor), "반분할");
    w.x = 644, w.y = 404, w.height = 388;
    CHECK_EQ(stateBadge(w, &monitor), "4분할");
    w.maximized = true;
    CHECK_EQ(stateBadge(w, &monitor), "최대화");
    w.fullscreen = true;
    CHECK_EQ(stateBadge(w, &monitor), "전체 화면");
}

TEST(monograms) {
    CHECK_EQ(monogram("firefox"), "F");
    CHECK_EQ(monogram("한글"), "한");
    CHECK_EQ(monogram(""), "?");
}

TEST(image_bridge) {
    auto picture = std::make_shared<os_services::RgbaImage>();
    picture->width = 2;
    picture->height = 1;
    picture->premultiplied = false;
    picture->pixels = {255, 0, 0, 255, 0, 0, 255, 128};
    const auto image = ui::toImage(picture, 2);
    REQUIRE(image != nullptr);
    CHECK_EQ(image->size().width, 1.0);
    CHECK_EQ(image->size().height, 0.5);
    std::vector<uint8_t> pixels;
    // Into a larger texture, as the renderer does when it rounds up
    REQUIRE(ui::rasterizeForTest(picture, 4, 2, {2, 1}, pixels));
    REQUIRE(pixels.size() == 32);
    CHECK(pixels[0] == 0 && pixels[1] == 0 && pixels[2] == 255 && pixels[3] == 255);     // BGRA
    CHECK(pixels[4] == 128 && pixels[5] == 0 && pixels[6] == 0 && pixels[7] == 128);     // premultiplied
    CHECK(pixels[8] == 0 && pixels[11] == 0 && pixels[16] == 0 && pixels[19] == 0);      // nothing beyond
    CHECK(ui::toImage(nullptr, 1) == nullptr);
    picture->pixels.resize(3);
    CHECK(ui::toImage(picture, 1) == nullptr);
}

TEST(gray_icons_take_the_tint) {
    os_services::RgbaImage icon;
    icon.width = 2;
    icon.height = 1;
    icon.premultiplied = true;
    icon.pixels = {200, 200, 200, 200, 0, 0, 0, 0}; // white at 78%
    CHECK(ui::isMonochrome(icon));
    icon.pixels = {40, 40, 40, 255, 48, 46, 44, 255};
    CHECK(ui::isMonochrome(icon));
    icon.pixels = {40, 40, 40, 255, 240, 240, 240, 255}; // black and white
    CHECK(!ui::isMonochrome(icon));
    icon.pixels = {200, 40, 40, 255, 200, 40, 40, 255};
    CHECK(!ui::isMonochrome(icon));
    icon.pixels = {0, 0, 0, 0, 0, 0, 0, 0};
    CHECK(!ui::isMonochrome(icon));
}

TEST(full_bleed_icons_get_a_margin) {
    os_services::RgbaImage icon;
    icon.width = icon.height = 5;
    icon.pixels.assign(5 * 5 * 4, 255);
    CHECK(ui::isFullBleed(icon));
    for (const size_t corner : {0, 4, 20, 24}) icon.pixels[corner * 4 + 3] = 0; // round corners
    CHECK(ui::isFullBleed(icon));
    icon.pixels[2 * 4 + 3] = 0; // a margin at the top
    CHECK(!ui::isFullBleed(icon));
    icon.pixels.resize(8);
    CHECK(!ui::isFullBleed(icon));
}

// Black and white only, and what is under the pointer never takes over from what is chosen
TEST(colors_have_no_hue) {
    namespace color = ui::color;
    for (const auto style : {uiui::UserInterfaceStyle::Light, uiui::UserInterfaceStyle::Dark}) {
        uiui::TraitCollection traits;
        traits.userInterfaceStyle = style;
        for (const auto *each : {&color::ink(), &color::faint(), &color::mark(), &color::hairline(), &color::pill(), &color::hover(),
                                 &color::pressed(), &color::inverse()}) {
            const auto c = each->components(traits);
            CHECK(c.red == c.green && c.green == c.blue && (c.red == 0 || c.red == 1));
        }
        const bool light = style == uiui::UserInterfaceStyle::Light;
        const auto ink = color::ink().components(traits), pill = color::pill().components(traits);
        CHECK(ink.red == (light ? 0 : 1) && std::abs(ink.alpha - (light ? .70f : 1)) < .001f);
        CHECK(pill.red == 1 && std::abs(pill.alpha - (light ? .70f : .11f)) < .001f);
        CHECK(color::hover().components(traits).alpha < color::pressed().components(traits).alpha);
        CHECK(color::pressed().components(traits).alpha < pill.alpha);
    }
}

int main(int argc, char **argv) {
    return check::runAll(argc, argv);
}
