#include "os_shell/bar/bar_model.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <numbers>
#include <utility>

namespace os_shell::bar {
namespace {
using os_services::HyprWindow;
using os_services::MenuItem;

constexpr int kTooltipRoom = 38;       // beside a horizontal bar: kGap, a tooltip and 2 to spare
constexpr int kTooltipRoomSide = 260;  // beside a rail, where tooltips lie across

double clampTo(double value, double low, double high) {
    return std::max(low, std::min(value, high));
}

std::string windowClass(const HyprWindow &window) {
    return window.appClass.empty() ? window.initialClass : window.appClass;
}
} // namespace

// ---- Geometry ----

BarEdge parseEdge(std::string_view name) {
    return name == "top" ? BarEdge::Top : name == "left" ? BarEdge::Left : name == "right" ? BarEdge::Right : BarEdge::Bottom;
}

BarGeometry barGeometry(BarEdge edge, bool autoHide, SizeD output) {
    BarGeometry g;
    g.edge = edge;
    g.vertical = edge == BarEdge::Left || edge == BarEdge::Right;
    g.thickness = g.vertical ? kRailWidth : kBarHeight;
    const int depth = barDepth(g.vertical);
    const int room = g.vertical ? kTooltipRoomSide : kTooltipRoom;
    const double width = g.vertical ? depth + room : output.width;
    const double height = g.vertical ? output.height : depth + room;
    g.surfaceWidth = g.vertical ? int(width) : 0;
    g.surfaceHeight = g.vertical ? 0 : int(height);
    g.exclusiveZone = autoHide ? -1 : depth;
    if (!autoHide) {
        (edge == BarEdge::Bottom  ? g.reserved.bottom
         : edge == BarEdge::Top   ? g.reserved.top
         : edge == BarEdge::Left  ? g.reserved.left
                                  : g.reserved.right) = depth;
    }
    const double across = g.vertical ? width : height;
    const double start = edge == BarEdge::Bottom || edge == BarEdge::Right ? across - depth : kEdgeMargin;
    const double inputStart = edge == BarEdge::Bottom || edge == BarEdge::Right ? across - depth : 0;
    if (g.vertical) {
        g.bar = {start, kEndMargin, double(g.thickness), height - 2 * kEndMargin};
        g.input = {inputStart, 0, double(depth), height};
    } else {
        g.bar = {kEndMargin, start, width - 2 * kEndMargin, double(g.thickness)};
        g.input = {0, inputStart, width, double(depth)};
    }
    g.surfaceOrigin = {edge == BarEdge::Right ? output.width - width : 0,
                       edge == BarEdge::Bottom ? output.height - height : 0};
    return g;
}

PointD BarGeometry::hiddenOffset() const {
    const double away = kEdgeMargin + thickness + 6;
    switch (edge) {
        case BarEdge::Bottom: return {0, away};
        case BarEdge::Top: return {0, -away};
        case BarEdge::Left: return {-away, 0};
        case BarEdge::Right: return {away, 0};
    }
    return {};
}

SensorGeometry sensorGeometry(BarEdge edge, SizeD output) {
    if (edge == BarEdge::Left || edge == BarEdge::Right) {
        return {kSensorThickness, std::max(1, int(std::lround(output.height)))};
    }
    return {std::max(1, int(std::lround(output.width))), kSensorThickness};
}

// ---- Auto-hide ----

bool barShouldShow(const VisibilityInputs &in) {
    return in.enabled && (!in.autoHide || !in.workspaceHasWindows || in.popupOpen || in.pointerOnBar || in.grace);
}

RectD barDodgeZone(BarEdge edge, SizeD output) {
    constexpr double kDodgeGap = 4;
    const double depth = barDepth(edge == BarEdge::Left || edge == BarEdge::Right) + kDodgeGap;
    switch (edge) {
        case BarEdge::Bottom: return {0, std::max(0.0, output.height - depth), output.width, depth};
        case BarEdge::Top: return {0, 0, output.width, depth};
        case BarEdge::Left: return {0, 0, depth, output.height};
        case BarEdge::Right: return {std::max(0.0, output.width - depth), 0, depth, output.height};
    }
    return {};
}

bool windowTouchesBar(const os_services::HyprWindow &window, BarEdge edge, PointD outputOrigin, SizeD outputSize) {
    if (window.fullscreen || window.maximized) return true;
    if (window.width <= 0 || window.height <= 0 || outputSize.width <= 0 || outputSize.height <= 0) return false;
    const RectD zone = barDodgeZone(edge, outputSize);
    const double wx = double(window.x) - outputOrigin.x;
    const double wy = double(window.y) - outputOrigin.y;
    const double ww = double(window.width);
    const double wh = double(window.height);
    return wx < zone.right() && wx + ww > zone.x && wy < zone.bottom() && wy + wh > zone.y;
}

// ---- Clock ----

std::chrono::nanoseconds untilNextMinute(const std::tm &local, long nanoseconds) {
    using namespace std::chrono;
    // A leap second is second 60
    const auto left = seconds(60 - std::clamp(local.tm_sec, 0, 59)) - std::chrono::nanoseconds(std::clamp(nanoseconds, 0L, 999'999'999L));
    return std::max<std::chrono::nanoseconds>(left, milliseconds(1));
}

std::string clockTime(const std::tm &local) {
    char text[32];
    const int hour = local.tm_hour % 12;
    std::snprintf(text, sizeof(text), "%s %d:%02d", local.tm_hour < 12 ? "오전" : "오후", hour ? hour : 12, local.tm_min);
    return text;
}

std::string clockDate(const std::tm &local) {
    char text[48];
    static constexpr const char *days[] = {"일", "월", "화", "수", "목", "금", "토"};
    std::snprintf(text, sizeof(text), "%d월 %d일 (%s)", local.tm_mon + 1, local.tm_mday, days[std::clamp(local.tm_wday, 0, 6)]);
    return text;
}

// ---- Apps ----

std::vector<AppGroup> groupApps(
    const std::vector<AppRef> &pinned,
    const std::vector<HyprWindow> &windows,
    std::string_view activeWindow,
    const AppLookup &lookup
) {
    std::vector<AppGroup> groups;
    const auto find = [&](const std::string &key) {
        return std::find_if(groups.begin(), groups.end(), [&](const AppGroup &group) { return group.key == key; });
    };
    for (const AppRef &app : pinned) {
        if (find(app.id) == groups.end()) {
            groups.push_back({.key = app.id, .appId = app.id, .label = app.name, .pinned = true,
                              .windows = {}, .focusedWindow = {}, .primaryWindow = {}, .title = {}});
        }
    }
    // The primary window is the focused one, then the last one used, and a parked one only without others
    struct Rank {
        bool parked = true;
        int history = std::numeric_limits<int>::max();
        bool operator<(const Rank &other) const {
            return parked != other.parked ? !parked : history < other.history;
        }
    };
    std::vector<std::optional<Rank>> best(groups.size());
    for (const HyprWindow &window : windows) {
        if (window.onAgentSpace()) {
            continue;
        }
        const std::string name = windowClass(window);
        const auto app = name.empty() || !lookup ? std::nullopt : lookup(name);
        const std::string key = app ? app->id : "class:" + (name.empty() ? window.address : name);
        auto group = find(key);
        if (group == groups.end()) {
            groups.push_back({.key = key, .appId = app ? app->id : "",
                              .label = app ? app->name : name.empty() ? window.title : name, .pinned = false,
                              .windows = {}, .focusedWindow = {}, .primaryWindow = {}, .title = {}});
            best.emplace_back();
            group = std::prev(groups.end());
        }
        group->windows.push_back(window.address);
        // A minimized window is never the one in use, even while Hyprland still says so: a click has to bring it back
        const bool active = !window.parked() && !activeWindow.empty() && window.address == activeWindow;
        if (active) {
            group->focusedWindow = window.address;
        }
        group->urgent |= window.urgent && !active;
        auto &current = best[size_t(group - groups.begin())];
        const Rank rank{window.parked(), active ? -1
                                         : window.focusHistoryId >= 0 ? window.focusHistoryId
                                                                      : std::numeric_limits<int>::max() - 1};
        if (!current || rank < *current) {
            current = rank;
            group->primaryWindow = window.address;
            group->title = window.title;
        }
    }
    for (AppGroup &group : groups) {
        group.urgent = group.urgent && !group.focused();
    }
    return groups;
}

void keepOrder(std::vector<AppGroup> &groups, const std::vector<AppGroup> &before) {
    const auto place = [](const auto &list, const auto &wanted, auto name) {
        return std::ranges::find(list, wanted, name) - list.begin(); // the end for what is new
    };
    const auto loose = std::ranges::find(groups, false, &AppGroup::pinned); // the pins come first, in their own order
    std::stable_sort(loose, groups.end(), [&](const AppGroup &a, const AppGroup &b) {
        return place(before, a.key, &AppGroup::key) < place(before, b.key, &AppGroup::key);
    });
    for (AppGroup &group : groups) {
        const auto old = group.windows.size() > 1 ? std::ranges::find(before, group.key, &AppGroup::key) : before.end();
        if (old != before.end()) {
            std::ranges::stable_sort(group.windows, {}, [&](const std::string &window) { return place(old->windows, window, std::identity{}); });
        }
    }
}

const std::vector<AppRef> &PinnedApps::read(const os_services::DesktopAppsService &apps, size_t limit) {
    Launches launches{.apps = apps.history().size()};
    for (const auto &[id, record] : apps.history()) {
        launches.count += record.count;
        launches.last = std::max(launches.last, record.lastMs);
    }
    if (!known_ || launches != launches_ || ids_ != apps.pinnedIds()) {
        known_ = true;
        launches_ = launches;
        ids_ = apps.pinnedIds();
        refs_.clear();
        for (const auto *app : apps.pinned(limit)) refs_.push_back({app->id, app->name});
    }
    return refs_;
}

std::vector<std::string> changePins(
    std::vector<std::string> shown, const std::vector<std::string> &all, const std::string &app, bool pin, size_t limit
) {
    std::erase(shown, app);
    const size_t last = std::min(shown.size(), std::max<size_t>(limit, 1) - 1);
    for (const std::string &id : all) {
        if (id != app && std::ranges::find(shown, id) == shown.end()) shown.push_back(id);
    }
    if (pin) shown.insert(shown.begin() + std::ptrdiff_t(last), app); // where the bar has it in any case
    return shown;
}

AppClick clickApp(const AppGroup &group, const std::vector<HyprWindow> &windows) {
    if (!group.running()) {
        return {AppClick::Kind::Launch, {}};
    }
    if (!group.focused()) {
        return {AppClick::Kind::Focus, group.primaryWindow};
    }
    if (group.windows.size() == 1) {
        return {AppClick::Kind::Park, group.focusedWindow};
    }
    // Parked windows wait until no other is left on a desktop
    std::vector<std::string> ring;
    for (const std::string &address : group.windows) {
        const auto window = std::find_if(windows.begin(), windows.end(), [&](const HyprWindow &w) { return w.address == address; });
        if (window != windows.end() && !window->parked()) {
            ring.push_back(address);
        }
    }
    if (ring.size() < 2) {
        ring = group.windows;
    }
    const auto at = std::find(ring.begin(), ring.end(), group.focusedWindow);
    const size_t next = at == ring.end() ? 0 : size_t(at - ring.begin() + 1) % ring.size();
    return {AppClick::Kind::Focus, ring[next]};
}

TileFit fitTiles(double available, size_t apps, double fullSlot, double minimumSlot) {
    if (apps == 0) {
        return {fullSlot, 0, false};
    }
    const double slot = std::floor(available / double(apps));
    if (slot >= minimumSlot) {
        return {std::min(slot, fullSlot), apps, false};
    }
    const double places = std::max(0.0, std::floor(available / minimumSlot));
    return {minimumSlot, places > 0 ? size_t(places) - 1 : 0, places > 0};
}

// ---- Menus ----

std::vector<MenuRow> menuRows(const MenuItem &level, const std::optional<std::string> &parentLabel) {
    std::vector<MenuRow> rows;
    if (parentLabel) {
        MenuRow back;
        back.kind = MenuRow::Kind::Back;
        back.label = parentLabel->empty() ? "뒤로" : *parentLabel;
        rows.push_back(std::move(back));
    }
    bool separates = false, any = false;
    for (const MenuItem &item : level.children) {
        if (!item.visible) {
            continue;
        }
        if (item.separator) {
            separates = any;
            continue;
        }
        if (std::exchange(separates, false)) {
            MenuRow line;
            line.kind = MenuRow::Kind::Separator;
            line.enabled = false;
            rows.push_back(std::move(line));
        }
        MenuRow row;
        row.id = item.id;
        row.label = item.label;
        row.iconName = item.iconName;
        row.icon = item.icon;
        row.enabled = item.enabled;
        row.submenu = item.submenu || !item.children.empty();
        row.toggle = item.toggle;
        row.checked = item.toggle != MenuItem::Toggle::None && item.checked;
        rows.push_back(std::move(row));
        any = true;
    }
    return rows;
}

bool samePicture(const os_services::ImagePtr &a, const os_services::ImagePtr &b) {
    return a == b || (a && b && a->width == b->width && a->height == b->height && a->pixels == b->pixels);
}

bool sameMenu(const MenuItem &a, const MenuItem &b) {
    return a.id == b.id && a.label == b.label && a.iconName == b.iconName && a.enabled == b.enabled && a.visible == b.visible &&
           a.separator == b.separator && a.submenu == b.submenu && a.toggle == b.toggle && a.checked == b.checked &&
           samePicture(a.icon, b.icon) && std::ranges::equal(a.children, b.children, sameMenu);
}

const MenuItem *menuLevel(const MenuItem &root, const std::vector<int> &path) {
    const MenuItem *level = &root;
    for (const int id : path) {
        const auto next = std::find_if(level->children.begin(), level->children.end(), [id](const MenuItem &item) { return item.id == id; });
        if (next == level->children.end()) {
            return nullptr;
        }
        level = &*next;
    }
    return level;
}

std::optional<MenuRefresh::Clock::duration> MenuRefresh::changed(Clock::time_point now) {
    if (std::exchange(busy_, true)) return {};
    return std::max(Clock::duration::zero(), next_ - now);
}

void MenuRefresh::answered(Clock::time_point now, bool news) {
    busy_ = false;
    pause_ = news ? kShortest : std::min(2 * pause_, kLongest);
    next_ = now + pause_;
}

double menuRowHeight(const MenuRow &row) {
    return row.kind == MenuRow::Kind::Separator ? 10 : 30;
}

double menuHeight(const std::vector<MenuRow> &rows) {
    double height = 0;
    for (const MenuRow &row : rows) {
        height += menuRowHeight(row);
    }
    return height;
}

int stepMenuRow(const std::vector<MenuRow> &rows, int from, int direction) {
    const int count = int(rows.size());
    int at = from < 0 ? (direction > 0 ? -1 : count) : from;
    for (int tries = 0; tries < count; ++tries) {
        at = (at + direction + count) % count;
        if (rows[size_t(at)].selectable()) {
            return at;
        }
    }
    return -1;
}

PointD popupOrigin(BarEdge edge, const RectD &anchor, SizeD size, SizeD output) {
    PointD at;
    if (edge == BarEdge::Left || edge == BarEdge::Right) {
        at.x = edge == BarEdge::Left ? anchor.right() + kGap : anchor.x - kGap - size.width;
        at.y = anchor.y + anchor.height / 2 - size.height / 2;
    } else {
        at.x = anchor.x + anchor.width / 2 - size.width / 2;
        at.y = edge == BarEdge::Top ? anchor.bottom() + kGap : anchor.y - kGap - size.height;
    }
    constexpr double margin = kEndMargin;
    return {std::round(clampTo(at.x, margin, std::max(margin, output.width - margin - size.width))),
            std::round(clampTo(at.y, margin, std::max(margin, output.height - margin - size.height)))};
}

PointD menuOrigin(PointD at, SizeD size, SizeD output) {
    const auto along = [](double from, double length, double room) {
        const double start = from + length > room - kEndMargin ? from - length : from;
        return std::round(clampTo(start, kEndMargin, std::max(double(kEndMargin), room - kEndMargin - length)));
    };
    return {along(at.x, size.width, output.width), along(at.y, size.height, output.height)};
}

// ---- Window preview ----

PreviewLayout previewLayout(BarEdge edge, const RectD &anchor, size_t cards, SizeD output) {
    const bool rail = edge == BarEdge::Left || edge == BarEdge::Right;
    const double count = double(std::max<size_t>(cards, 1));
    const double room = (rail ? output.height : output.width) - 2 * kEndMargin;
    PreviewLayout out;
    const auto along = [count](double each) { return 2 * kPreviewPad + count * each + (count - 1) * kPreviewCardGap; };
    SizeD size;
    if (rail) {
        out.cardWidth = kPreviewCardWidth;
        out.content = {kPreviewCardWidth + 2 * kPreviewPad, along(kPreviewCardHeight)};
        size = {out.content.width, std::min(out.content.height, std::max(room, kPreviewCardHeight + 2 * kPreviewPad))};
    } else {
        // Narrower cards before any of them has to scroll
        const double share = std::floor((room - 2 * kPreviewPad - (count - 1) * kPreviewCardGap) / count);
        out.cardWidth = std::clamp(share, kPreviewNarrowest, kPreviewCardWidth);
        out.content = {along(out.cardWidth), kPreviewCardHeight + 2 * kPreviewPad};
        size = {std::min(out.content.width, std::max(room, kPreviewNarrowest + 2 * kPreviewPad)), out.content.height};
    }
    out.scrolls = out.content.width > size.width + .5 || out.content.height > size.height + .5;
    const PointD at = popupOrigin(edge, anchor, size, output);
    if (rail) {
        const bool left = edge == BarEdge::Left;
        out.surface = {left ? at.x - kGap : at.x, 0, size.width + kGap, output.height};
        out.glass = {left ? double(kGap) : 0, at.y, size.width, size.height};
        out.input = {0, at.y, out.surface.width, size.height};
    } else {
        const bool top = edge == BarEdge::Top;
        out.surface = {0, top ? at.y - kGap : at.y, output.width, size.height + kGap};
        out.glass = {at.x, top ? double(kGap) : 0, size.width, size.height};
        out.input = {at.x, 0, size.width, out.surface.height};
    }
    return out;
}

RectD previewCard(const PreviewLayout &layout, BarEdge edge, size_t index) {
    const bool rail = edge == BarEdge::Left || edge == BarEdge::Right;
    const double at = kPreviewPad + double(index) * ((rail ? kPreviewCardHeight : layout.cardWidth) + kPreviewCardGap);
    return {rail ? kPreviewPad : at, rail ? at : kPreviewPad, layout.cardWidth, kPreviewCardHeight};
}

bool headsFor(BarEdge edge, PointD from, PointD to, const RectD &target) {
    // As if the bar were at the bottom: `deep` counts away from it
    const bool rail = edge == BarEdge::Left || edge == BarEdge::Right;
    const double way = edge == BarEdge::Bottom || edge == BarEdge::Right ? -1 : 1;
    const double deep = way * (rail ? to.x - from.x : to.y - from.y), along = rail ? to.y - from.y : to.x - from.x;
    constexpr double kShallowest = .2; // what a hand that follows the bar strays from it
    if (deep <= 0 || deep < kShallowest * std::abs(along)) return false;
    const double here = rail ? to.x : to.y, side = rail ? to.y : to.x;
    const double a = way * ((rail ? target.x : target.y) - here), b = way * ((rail ? target.right() : target.bottom()) - here);
    const double near = std::max(0., std::min(a, b)), far = std::max(a, b);
    if (far <= 0) return false; // past it
    const double enters = side + along / deep * near, leaves = side + along / deep * far;
    const double start = rail ? target.y : target.x, end = rail ? target.bottom() : target.right();
    return std::max(enters, leaves) >= start && std::min(enters, leaves) <= end;
}

// ---- Spatial ring ----

namespace {
constexpr std::array<RingAction, kRingSectors> kRing{
    RingAction::Maximize, RingAction::ToggleFloating, RingAction::SnapRight, RingAction::Park,
    RingAction::AskAgent, RingAction::Close,          RingAction::SnapLeft,  RingAction::Cancel,
};
} // namespace

RingAction ringAction(int sector) {
    return sector >= 0 && sector < kRingSectors ? kRing[size_t(sector)] : RingAction::Cancel;
}

int ringSector(RingAction action) {
    return int(std::find(kRing.begin(), kRing.end(), action) - kRing.begin());
}

int ringSector(double dx, double dy) {
    const double distance = std::hypot(dx, dy);
    if (distance < kRingHub || distance > kRingRadius) {
        return -1;
    }
    const double turn = std::atan2(dx, -dy) / (2 * std::numbers::pi); // clockwise from the top
    return int(std::floor(turn * kRingSectors + 0.5) + kRingSectors) % kRingSectors;
}

PointD ringCenter(std::optional<PointD> at, SizeD output) {
    const double reach = kRingRadius + kRingScreenMargin;
    const auto place = [reach](double value, double span) {
        return std::round(span < 2 * reach ? span / 2 : clampTo(value, reach, span - reach));
    };
    const PointD wanted = at.value_or(PointD{output.width / 2, output.height / 2});
    return {place(wanted.x, output.width), place(wanted.y, output.height)};
}

int turnRing(int sector, Arrow arrow) {
    const int target = arrow == Arrow::Up ? 0 : arrow == Arrow::Right ? 2 : arrow == Arrow::Down ? 4 : 6;
    const int turn = sector < 0 ? 0 : (target - sector + kRingSectors) % kRingSectors;
    if (sector < 0 || turn == 0 || turn == kRingSectors / 2) {
        return target;
    }
    return (sector + (turn < kRingSectors / 2 ? 1 : kRingSectors - 1)) % kRingSectors;
}

bool ringActionNeedsWindow(RingAction action) {
    return action != RingAction::AskAgent && action != RingAction::Cancel;
}

// ---- Overview ----

GridFit fitGrid(size_t count, SizeD available, double aspect, double chromeHeight, double gap) {
    constexpr double kMinimum = 232, kMaximum = 620;
    const int n = int(count);
    GridFit fit;
    if (n == 0) {
        return fit;
    }
    const auto columnWidth = [&](int columns) { return (available.width - gap * (columns - 1)) / columns; };
    for (int columns = 1; columns <= n; ++columns) {
        const int rows = (n + columns - 1) / columns;
        const double tallest = (available.height - gap * (rows - 1)) / rows;
        const double width = std::min({columnWidth(columns), kMaximum, (tallest - chromeHeight) / aspect});
        if (width > fit.tileWidth) {
            fit.columns = columns;
            fit.tileWidth = width;
        }
    }
    if (fit.tileWidth < kMinimum) {
        fit.columns = std::clamp(int((available.width + gap) / (kMinimum + gap)), 1, n);
        fit.tileWidth = std::max(1.0, std::min(columnWidth(fit.columns), kMaximum));
    }
    fit.tileWidth = std::floor(fit.tileWidth);
    fit.rows = (n + fit.columns - 1) / fit.columns;
    fit.tileHeight = std::floor(fit.tileWidth * aspect + chromeHeight);
    fit.height = fit.rows * fit.tileHeight + (fit.rows - 1) * gap;
    fit.scrolls = fit.height > available.height;
    return fit;
}

RectD gridTile(const GridFit &fit, size_t index, size_t count, SizeD available, double gap) {
    const int row = int(index) / fit.columns, column = int(index) % fit.columns;
    const int inRow = std::min(fit.columns, int(count) - row * fit.columns);
    const double used = inRow * fit.tileWidth + (inRow - 1) * gap;
    const double top = std::max(0.0, std::floor((available.height - fit.height) / 2));
    return {std::round((available.width - used) / 2) + column * (fit.tileWidth + gap), top + row * (fit.tileHeight + gap),
            fit.tileWidth, fit.tileHeight};
}

std::vector<const HyprWindow *>
overviewWindows(const std::vector<HyprWindow> &windows, bool allWorkspaces, int focusedWorkspace) {
    std::vector<const HyprWindow *> shown;
    for (const HyprWindow &window : windows) {
        if (allWorkspaces || window.workspaceId == focusedWorkspace) {
            shown.push_back(&window);
        }
    }
    const auto rank = [](const HyprWindow *window) {
        return window->workspaceId > 0 ? window->workspaceId : std::numeric_limits<int>::max();
    };
    std::stable_sort(shown.begin(), shown.end(), [&](const auto *a, const auto *b) { return rank(a) < rank(b); });
    return shown;
}

std::string workspaceBadge(const HyprWindow &window) {
    if (window.parked()) {
        return "버블";
    }
    if (window.peeked()) {
        return "숨김";
    }
    if (window.onAgentSpace()) {
        return "에이전트 " + std::to_string(window.workspaceId - os_services::kAgentSpaceFirst + 1);
    }
    if (window.workspaceId > 0) {
        return "공간 " + std::to_string(window.workspaceId);
    }
    constexpr std::string_view special = "special:";
    return window.workspaceName.starts_with(special) ? window.workspaceName.substr(special.size()) : window.workspaceName;
}

std::string stateBadge(const HyprWindow &window, const os_services::HyprMonitor *monitor) {
    if (window.fullscreen) {
        return "전체 화면";
    }
    if (window.maximized) {
        return "최대화";
    }
    if (!window.floating) {
        return "";
    }
    if (monitor && monitor->scale > 0) {
        // Snapping leaves windows floating, over a half or a quarter of the screen less its margins
        const bool turned = monitor->transform % 2 != 0;
        const double width = (turned ? monitor->height : monitor->width) / monitor->scale;
        const double height = (turned ? monitor->width : monitor->height) / monitor->scale;
        const double x = window.x - monitor->x, y = window.y - monitor->y;
        const auto near = [](double value, double share, double tolerance) { return std::abs(value - share) <= tolerance; };
        const bool half = near(window.width, width / 2, width * 0.04);
        const bool side = near(x, 0, width * 0.04) || near(x + window.width, width, width * 0.04);
        if (half && side && window.height >= height * 0.82) {
            return "반분할";
        }
        const bool end = near(y, 0, height * 0.12) || near(y + window.height, height, height * 0.12);
        if (half && side && end && near(window.height, height / 2, height * 0.08)) {
            return "4분할";
        }
    }
    return "플로팅";
}

std::string monogram(std::string_view label) {
    if (label.empty()) {
        return "?";
    }
    const auto lead = static_cast<unsigned char>(label.front());
    const size_t length = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
    std::string first(label.substr(0, length));
    if (length == 1 && first[0] >= 'a' && first[0] <= 'z') {
        first[0] = char(first[0] - 'a' + 'A');
    }
    return first;
}

} // namespace os_shell::bar
