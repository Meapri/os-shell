// What the bar, its menus, the ring and the overview decide before anything is drawn. No Wayland, no views.
#pragma once

#include "os_services/desktop_apps_service.hpp"
#include "os_services/hyprland_service.hpp"
#include "os_services/sni_tray_service.hpp"

#include <chrono>
#include <ctime>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace os_shell::bar {

struct RectD {
    double x = 0, y = 0, width = 0, height = 0;
    bool operator==(const RectD &) const = default;
    double right() const { return x + width; }
    double bottom() const { return y + height; }
};
struct SizeD {
    double width = 0, height = 0;
    bool operator==(const SizeD &) const = default;
};
struct PointD {
    double x = 0, y = 0;
    bool operator==(const PointD &) const = default;
};

// ---- Geometry ----

enum class BarEdge { Bottom, Top, Left, Right };
BarEdge parseEdge(std::string_view name); // anything unknown is the bottom

inline constexpr int kBarHeight = 40;     // docked to the top or bottom
inline constexpr int kRailWidth = 40;     // docked to a side
inline constexpr int kEdgeMargin = 8;     // to the edge it is docked to
inline constexpr int kEndMargin = 8;      // to the screen's other two edges
inline constexpr int kGap = 8;            // between two pieces of glass
// How far a shown bar reaches into the screen, which is also what one that stays reserves. The menus use it too.
constexpr int barDepth(bool vertical) { return kEdgeMargin + (vertical ? kRailWidth : kBarHeight); }
inline constexpr int kSensorThickness = 4;

struct BarGeometry {
    BarEdge edge = BarEdge::Bottom;
    bool vertical = false;
    int thickness = kBarHeight;
    // The layer surface spans the edge. A zero stretches it.
    int surfaceWidth = 0, surfaceHeight = 0;
    int exclusiveZone = -1; // -1 while the bar hides by itself: windows get the whole screen
    os_services::Insets reserved;
    // In surface coordinates: the glass, what takes the pointer (the bar and the gap to its edge, so a
    // pointer thrown at the edge hits), and the surface's origin on the output.
    RectD bar, input;
    PointD surfaceOrigin;
    double length() const { return vertical ? bar.height : bar.width; }
    // How far the bar moves to be off the screen
    PointD hiddenOffset() const;
};
BarGeometry barGeometry(BarEdge edge, bool autoHide, SizeD output);

struct SensorGeometry {
    int width = 0, height = 0;
};
// Centered on the edge, so the screen corners never set it off
SensorGeometry sensorGeometry(BarEdge edge, SizeD output);

// ---- Auto-hide ----

struct VisibilityInputs {
    bool enabled = true; // the shell wants a bar at all
    bool autoHide = true;
    bool workspaceHasWindows = false; // in intellihide: a visible window on this workspace touches the bar zone
    bool popupOpen = false;
    bool pointerOnBar = false;
    bool grace = false; // just revealed, or just left
};
bool barShouldShow(const VisibilityInputs &inputs);
RectD barDodgeZone(BarEdge edge, SizeD output);
bool windowTouchesBar(const os_services::HyprWindow &window, BarEdge edge, PointD outputOrigin, SizeD outputSize);

// ---- Clock ----

// To the next full minute. Never zero.
std::chrono::nanoseconds untilNextMinute(const std::tm &local, long nanoseconds);
std::string clockTime(const std::tm &local); // "오후 3:07"
std::string clockDate(const std::tm &local); // "12월 30일 (수)"

// ---- Apps ----

struct AppRef {
    std::string id, name;
    bool operator==(const AppRef &) const = default;
};

struct AppGroup {
    std::string key;   // the app's id, or "class:…" for a window without a desktop entry
    std::string appId; // "" without a desktop entry
    std::string label;
    bool pinned = false;
    std::vector<std::string> windows; // addresses
    std::string focusedWindow;        // "" when none of them is focused
    std::string primaryWindow;        // what a click brings up
    std::string title;                // of the primary window
    bool urgent = false;
    bool running() const { return !windows.empty(); }
    bool focused() const { return !focusedWindow.empty(); }
    bool operator==(const AppGroup &) const = default;
};

using AppLookup = std::function<std::optional<AppRef>(std::string_view windowClass)>;

// One entry per app: the pins in their order, then the other running apps in the order they opened.
// Windows on Agent Spaces stay off the bar. Minimized ones stay on it: a click brings them back.
std::vector<AppGroup> groupApps(
    const std::vector<AppRef> &pinned,
    const std::vector<os_services::HyprWindow> &windows,
    std::string_view activeWindow,
    const AppLookup &lookup
);

// Hyprland lists its windows from the lowest to the highest, so bringing one forward moves it. What the bar showed
// before keeps its place, the windows of an app too, and what is new comes after it.
void keepOrder(std::vector<AppGroup> &groups, const std::vector<AppGroup> &before);

// The pins of the bar. Where the user has chosen none they come from what was launched, and finding those looks at every
// app there is. So they are read again only after the choice or the launches changed, which no signal tells.
class PinnedApps {
    public:
    const std::vector<AppRef> &read(const os_services::DesktopAppsService &apps, size_t limit);
    void forget() { known_ = false; } // the apps themselves changed

    private:
    struct Launches {
        size_t apps = 0;
        int64_t count = 0, last = 0;
        bool operator==(const Launches &) const = default;
    };
    bool known_ = false;
    std::vector<std::string> ids_;
    Launches launches_;
    std::vector<AppRef> refs_;
};

// The whole list of pins after the bar took an app on or off. The bar shows only the first `limit` of them, `shown`, and
// the Start menu the rest as well, which must outlive a change here. `all` names apps by their ids.
std::vector<std::string> changePins(
    std::vector<std::string> shown, const std::vector<std::string> &all, const std::string &app, bool pin, size_t limit
);

struct AppClick {
    enum class Kind { Launch, Focus, Park } kind = Kind::Launch;
    std::string window;
    bool operator==(const AppClick &) const = default;
};
// Launches, focuses, then walks through the app's windows. The only window of a focused app is parked.
AppClick clickApp(const AppGroup &group, const std::vector<os_services::HyprWindow> &windows);

// How the tiles share what the outer clusters leave: full slots, then narrower ones, then a "more" tile.
struct TileFit {
    double slot = 0;
    size_t visible = 0; // apps that get a tile
    bool overflow = false;
};
TileFit fitTiles(double available, size_t apps, double fullSlot, double minimumSlot);

// ---- Menus ----

struct MenuRow {
    enum class Kind { Item, Separator, Back } kind = Kind::Item;
    int id = 0;
    std::string label;
    std::string iconName;
    os_services::ImagePtr icon;
    bool enabled = true, submenu = false;
    os_services::MenuItem::Toggle toggle = os_services::MenuItem::Toggle::None;
    bool checked = false;
    bool selectable() const { return kind == Kind::Back || (kind == Kind::Item && enabled); }
};
// The rows one level shows: hidden items are left out, and separators only stand between items.
// `parentLabel` adds a row that leads back.
std::vector<MenuRow> menuRows(const os_services::MenuItem &level, const std::optional<std::string> &parentLabel = {});
bool samePicture(const os_services::ImagePtr &a, const os_services::ImagePtr &b);
bool sameMenu(const os_services::MenuItem &a, const os_services::MenuItem &b);
// The level below `root` that `path` leads to, or nullptr when the app has removed it meanwhile
const os_services::MenuItem *menuLevel(const os_services::MenuItem &root, const std::vector<int> &path);

// When to ask for an open menu again, whose app said that it changed. Some apps say so whenever they are asked, which
// would go on without end: each answer without news makes the next wait longer.
class MenuRefresh {
    public:
    using Clock = std::chrono::steady_clock;
    static constexpr Clock::duration kShortest = std::chrono::milliseconds(150), kLongest = std::chrono::milliseconds(2400);
    // How long to wait before asking. Nothing while an answer is under way: it comes after all that was said before it.
    std::optional<Clock::duration> changed(Clock::time_point now);
    void answered(Clock::time_point now, bool news);

    private:
    bool busy_ = false;
    Clock::duration pause_ = kShortest;
    Clock::time_point next_{};
};

double menuRowHeight(const MenuRow &row);
double menuHeight(const std::vector<MenuRow> &rows);
// The next selectable row in a direction, around the ends; -1 when there is none
int stepMenuRow(const std::vector<MenuRow> &rows, int from, int direction);

// Where a popup of `size` goes for something at `anchor` on the output: on the inner side of the bar,
// centered on it and within the screen
PointD popupOrigin(BarEdge edge, const RectD &anchor, SizeD size, SizeD output);
// Where a menu of `size` goes that was asked for at a point: below and right of it, or to the side with room
PointD menuOrigin(PointD at, SizeD size, SizeD output);

// ---- Window preview ----

// Glass around cards around thumbnails, each corner concentric with the one around it: 16, 11 and 7
inline constexpr double kPreviewRadius = 16, kPreviewPad = 5, kPreviewCardGap = 4;
inline constexpr double kPreviewCardWidth = 204, kPreviewCardHeight = 146, kPreviewNarrowest = 152;

// The preview's layer surface spans the bar's side of the output and is as deep as one row (or column) of cards with the
// gap to the bar. It depends on nothing else, so the glass goes from app to app, and grows and shrinks, within it: no
// configure, no new swapchain.
struct PreviewLayout {
    RectD surface;      // on the output
    RectD glass;        // in the surface
    RectD input;        // in the surface: the glass and the gap between it and the bar, which the pointer has to cross
    double cardWidth = 0;
    SizeD content;      // of all cards with the padding around them; larger than the glass when they scroll
    bool scrolls = false;
};
PreviewLayout previewLayout(BarEdge edge, const RectD &anchor, size_t cards, SizeD output);
RectD previewCard(const PreviewLayout &layout, BarEdge edge, size_t index); // in the content

// Whether a pointer that went from `from` to `to` is on its way to `target`, which lies on the inner side of the bar.
// It crosses other icons then, and they must not take the preview away from under it. Along the bar does not count.
bool headsFor(BarEdge edge, PointD from, PointD to, const RectD &target);

// ---- Spatial ring ----

enum class RingAction { SnapLeft, SnapRight, Maximize, ToggleFloating, Park, AskAgent, Close, Cancel };
inline constexpr int kRingSectors = 8;
inline constexpr double kRingRadius = 134;      // of what takes the pointer
inline constexpr double kRingHub = 31;          // of the hub, which cancels: as large as the pieces around it
inline constexpr double kRingItemRadius = 91.5; // of the circle the eight pieces of glass stand on
inline constexpr double kRingItem = 62;         // across one of them: kGap to its neighbors
inline constexpr double kRingScreenMargin = 8;

// Clockwise from the top
RingAction ringAction(int sector);
int ringSector(RingAction action);
int ringSector(double dx, double dy); // from the center; -1 on the hub and outside
// The center of the ring for a pointer at `at`; the center of the output without one
PointD ringCenter(std::optional<PointD> at, SizeD output);
enum class Arrow { Left, Right, Up, Down };
// The first press goes straight to that side, more turn the selection towards it
int turnRing(int sector, Arrow arrow);
bool ringActionNeedsWindow(RingAction action);

// ---- Overview ----

struct GridFit {
    int columns = 1, rows = 0;
    double tileWidth = 0, tileHeight = 0;
    double height = 0; // of all rows
    bool scrolls = false;
};
// The columns that make the previews largest. `aspect` is the preview's height by its width.
GridFit fitGrid(size_t count, SizeD available, double aspect, double chromeHeight, double gap);
RectD gridTile(const GridFit &fit, size_t index, size_t count, SizeD available, double gap);
// The windows an overview shows, by workspace; special workspaces come last
std::vector<const os_services::HyprWindow *>
overviewWindows(const std::vector<os_services::HyprWindow> &windows, bool allWorkspaces, int focusedWorkspace);
std::string workspaceBadge(const os_services::HyprWindow &window);
// "최대화", "반분할", "플로팅" and so on; "" for a tiled window
std::string stateBadge(const os_services::HyprWindow &window, const os_services::HyprMonitor *monitor);

// The first character, for an app without an icon
std::string monogram(std::string_view label);

} // namespace os_shell::bar
