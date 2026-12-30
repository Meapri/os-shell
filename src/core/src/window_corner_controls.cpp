#include "os_shell/core/window_corner_controls.hpp"

#include "os_shell/core/snap_preview_panel.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace os_shell::core {
namespace {

using uiui::wayland::Rect;
using std::chrono::milliseconds;

using Layout = CornerControlsLayout;
constexpr double kPillInset = 4, kPillTop = 6, kPopoverGap = 6;
// Room for the shadows around the pill and the popover
constexpr double kPad = 8;
constexpr double kSurfaceWidth = kPillInset + Layout::kPopoverWidth + kPad + 4;
constexpr double kSurfaceHeight = kPillTop + Layout::kPillHeight + kPopoverGap + Layout::kPopoverHeight + kPad;
constexpr double kMinWidth = 180, kMinHeight = 120; // smaller windows have no room for the pill
constexpr double kButtonWidth = 34, kButtonHeight = 24;
constexpr auto kGrace = milliseconds(260), kPopoverDelay = milliseconds(240), kRearm = milliseconds(500);
constexpr const char *kCaption = "창 배치";

bool contains(const Rect &rect, const ipr::Point &point) {
    return point.x >= rect.x && point.y >= rect.y && point.x < rect.x + rect.width && point.y < rect.y + rect.height;
}

ipr::Rect frame(const Rect &rect) {
    return {rect.x, rect.y, rect.width, rect.height};
}

// What joins the pill to the window's edges. It covers the strip as well, or a pointer resting beside the
// pill would close it, land on the strip and open it again.
Rect bridge(const Layout &layout) {
    return {
        layout.strip.x, layout.strip.y, layout.strip.width, layout.pill.y + layout.pill.height - layout.strip.y
    };
}

Rect popoverBridge(const Layout &layout) {
    const double top = layout.above ? layout.popover.y + layout.popover.height : layout.pill.y + layout.pill.height;
    const double bottom = layout.above ? layout.pill.y : layout.popover.y;
    return {layout.pill.x, top, layout.pill.width, bottom - top};
}

uiui::Color plate(bool light) {
    return light ? uiui::Color(1, 1, 1, 1) : uiui::Color(0.110f, 0.110f, 0.122f, 1);
}
uiui::Color plateEdge(bool light) {
    return light ? uiui::Color(0, 0, 0, 0.16f) : uiui::Color(1, 1, 1, 0.20f);
}
uiui::Color cellRest(bool light) {
    return light ? uiui::Color(0, 0, 0, 0.12f) : uiui::Color(1, 1, 1, 0.20f);
}
uiui::Color accentPressed(bool light) {
    return light ? uiui::Color(0, 0.40f, 0.86f, 1) : uiui::Color(0.03f, 0.44f, 0.88f, 1);
}
uiui::Color redPressed(bool light) {
    return light ? uiui::Color(0.72f, 0.11f, 0.11f, 1) : uiui::Color(0.80f, 0.20f, 0.17f, 1);
}
uiui::Color white(bool) {
    return uiui::Color::white();
}

// Opaque: it covers the close button that Electron apps draw in the same corner
std::shared_ptr<uiui::View> makePlate(double radius) {
    auto view = std::make_shared<uiui::View>();
    view->setBackgroundColor(ink(plate));
    view->layer()->setCornerRadius(radius);
    view->layer()->setShadowColor(ipr::Color{0, 0, 0, 1});
    view->layer()->setShadowOpacity(0.22f);
    view->layer()->setShadowRadius(4);
    view->layer()->setShadowOffset({0, 2});
    view->layer()->setShadowPathIsBounds(true);
    return view;
}

void addEdge(uiui::View &view, double radius, double width, double height) {
    auto edge = std::make_shared<OutlineView>(radius, 1, ink(plateEdge));
    edge->setFrame({0, 0, width, height});
    view.addSubview(edge);
}

const char *zoneLabel(std::string_view zone) {
    static constexpr std::pair<std::string_view, const char *> kLabels[] = {
        {"left", "왼쪽 절반"},      {"right", "오른쪽 절반"},      {"top-left", "왼쪽 위"},
        {"top-right", "오른쪽 위"}, {"bottom-left", "왼쪽 아래"}, {"bottom-right", "오른쪽 아래"},
        {"maximize", "최대화"},     {"center", "가운데"}};
    for (const auto &[name, label] : kLabels) {
        if (name == zone) return label;
    }
    return kCaption;
}

} // namespace

CornerControlsLayout CornerControlsLayout::make(const Rect &window, uiui::wayland::Size output, bool left) {
    CornerControlsLayout out;
    const double right = window.x + window.width;
    // All on the output first
    Rect strip{left ? window.x : right - kStripWidth, window.y, kStripWidth, kStripHeight};
    Rect pill{left ? window.x + kPillInset : right - kPillInset - kPillWidth, window.y + kPillTop, kPillWidth, kPillHeight};
    const double below = pill.y + kPillHeight + kPopoverGap, over = pill.y - kPopoverGap - kPopoverHeight;
    out.above = below + kPopoverHeight + kPad > output.height && over >= 0;
    Rect popover{left ? pill.x : pill.x + kPillWidth - kPopoverWidth, out.above ? over : below, kPopoverWidth, kPopoverHeight};
    popover.x = std::max(kPillInset, std::min(popover.x, output.width - kPopoverWidth - kPillInset));

    out.surface.width = kSurfaceWidth;
    out.surface.height = kSurfaceHeight;
    // Flush with the window's corner, where it can: a pointer flung into the corner of the screen stops on
    // its very last pixel, so that one has to count too.
    out.surface.x = std::clamp(left ? window.x : right - kSurfaceWidth, 0.0, std::max(0.0, output.width - kSurfaceWidth));
    out.surface.y = out.above ? std::max(0.0, over - kPad) : window.y;
    for (Rect *rect : {&strip, &pill, &popover}) {
        rect->x -= out.surface.x;
        rect->y -= out.surface.y;
    }
    out.strip = strip;
    out.pill = pill;
    out.popover = popover;
    return out;
}

// Follows the pointer over everything the surface takes input for
class WindowCornerControlsPanel::RootView final : public uiui::View {
public:
    std::function<void()> onMove, onLeave;
    std::optional<ipr::Point> pointer;

    static std::shared_ptr<RootView> create() {
        auto view = std::make_shared<RootView>();
        auto hover = std::make_shared<PanelHoverRecognizer>();
        hover->addTarget(view, &RootView::hoverDidChange);
        view->addGestureRecognizer(hover);
        return view;
    }

private:
    void hoverDidChange(uiui::HoverGestureRecognizer &recognizer) {
        const auto state = recognizer.state();
        if (state == uiui::GestureState::Began || state == uiui::GestureState::Changed) {
            pointer = recognizer.locationInView(shared_from_this());
            if (pointer && onMove) onMove();
        } else {
            pointer.reset();
            if (onLeave) onLeave();
        }
    }
};

WindowCornerControlsPanel::WindowCornerControlsPanel(ShellContext &context)
    : context_(context), hideGrace_(context.app.loop(), [this] { collapse(false); }),
      popoverDelay_(context.app.loop(), [this] { setPopoverOpen(expanded_); }),
      popoverGrace_(context.app.loop(), [this] { setPopoverOpen(false); }),
      rearm_(context.app.loop(), [this] { armed_ = true; }), poll_(context.app.loop(), [this] { poll(); }),
      settle_(context.app.loop(), [this] { sync(); }),
      deferred_(context.app.loop()) {
    build();
    if (auto *hypr = context.services.hypr) {
        changedId_ = hypr->changed.connect([this] { sync(); });
        // The service already applied these when it compares, and then sees no change to announce. The next
        // window may be about to take over, so this looks a little later.
        eventId_ = hypr->event.connect([this](const std::string &name, const std::string &) {
            if (name == "closewindow" || name == "changefloatingmode") settle_.start(std::chrono::milliseconds(40));
        });
    }
    if (auto *system = context.services.system) prefsId_ = system->prefsChanged.connect([this] { sync(); });
    sync();
}

WindowCornerControlsPanel::~WindowCornerControlsPanel() {
    shutdown();
}

// ---- Views ----

void WindowCornerControlsPanel::build() {
    auto config = uiui::wayland::panels::windowControls({int32_t(kSurfaceWidth), int32_t(kSurfaceHeight)});
    config.exclusiveZone = -1; // margins count from the output's edges, whatever the bar reserves
    host_ = uiui::LinuxHost::createPanel(context_.app, config, context_.makeBackend(), [this] {
        root_ = RootView::create();
        root_->onMove = [this] { pointerDidMove(); };
        root_->onLeave = [this] { pointerDidLeave(); };

        // Shows where the controls are before they open
        grip_ = std::make_shared<uiui::View>();
        grip_->setBackgroundColor(ink(ShellPalette::inkMuted).withAlphaComponent(0.45f));
        grip_->layer()->setCornerRadius(1);
        root_->addSubview(grip_);

        pill_ = makePlate(9);
        pill_->setAlpha(0);
        const auto button = [this](std::string_view symbol, double size, PressableView::Fill fill) {
            auto view = PressableView::create(7);
            view->setFill(std::move(fill));
            auto icon = makeSymbolView(symbol, size, ShellPalette::inkPrimary, uiui::ImageSymbolWeight::Semibold);
            icon->setFrame({0, 0, kButtonWidth, kButtonHeight});
            view->addSubview(icon);
            pill_->addSubview(view);
            return std::pair(view, icon);
        };
        const PressableView::Fill plain{
            .rest = uiui::Color::clear(),
            .hovered = ink(ShellPalette::surfaceHover),
            .pressed = ink([](bool light) { return light ? uiui::Color(0, 0, 0, 0.16f) : uiui::Color(1, 1, 1, 0.24f); })
        };
        park_ = button("minus", 12, plain).first;
        std::tie(layoutButton_, layoutIcon_) = button("square", 11, plain);
        const auto [close, cross] = button(
            "xmark", 11.5,
            {.rest = uiui::Color::clear(), .hovered = ink(ShellPalette::red), .pressed = ink(redPressed)}
        );
        close_ = close;
        addEdge(*pill_, 9, Layout::kPillWidth, Layout::kPillHeight);

        park_->onPrimary = [this] { act([](auto &hypr, const auto &window) { hypr.parkToBubble(window); }); };
        close_->onPrimary = [this] { act([](auto &hypr, const auto &window) { hypr.closeWindow(window); }); };
        close_->onHover = [icon = cross](bool hovered) { icon->setTintColor(ink(hovered ? white : ShellPalette::inkPrimary)); };
        layoutButton_->onPrimary = [this] { toggleLayout(); };
        layoutButton_->onHover = [this](bool hovered) {
            if (!hovered) popoverDelay_.stop();
            else if (!popoverOpen_) popoverDelay_.start(kPopoverDelay);
        };

        popover_ = makePopover();
        popover_->setAlpha(0);
        root_->addSubview(popover_);
        root_->addSubview(pill_);
        auto controller = std::make_shared<uiui::ViewController>();
        controller->setView(root_);
        return controller;
    });
    // Only the popover is glass: the pill has to cover what the window draws below it
    applyPanelProfile(*host_, popoverGlass_, uiui::wayland::GlassProfile::Clear);
    enableHover(*host_);
    host_->setAppearance(context_.uiStyle());
}

// Four sketches of a screen. Every pane is a button of its own, as in Windows 11.
std::shared_ptr<uiui::View> WindowCornerControlsPanel::makePopover() {
    constexpr double kPadding = 10, kTileWidth = 93, kTileHeight = 58, kTileGap = 6, kPane = 5, kPaneGap = 3;
    auto popover = std::make_shared<uiui::View>();
    popoverGlass_ = makeCompositorGlassCard(14);
    popoverGlass_->setFrame({0, 0, Layout::kPopoverWidth, Layout::kPopoverHeight});
    popoverGlass_->setUserInteractionEnabled(false);
    auto veil = makeTextVeil(14);
    veil->setFrame({0, 0, Layout::kPopoverWidth, Layout::kPopoverHeight});
    popoverGlass_->contentView()->addSubview(veil);
    popover->addSubview(popoverGlass_); // the rest goes beside it: glass turns the text inside it vibrant

    struct Pane {
        const char *zone;
        double x, y, width, height; // shares of the tile
    };
    static const std::vector<std::vector<Pane>> kTiles{
        {{"left", 0, 0, 0.5, 1}, {"right", 0.5, 0, 0.5, 1}},
        {{"top-left", 0, 0, 0.5, 0.5},
         {"top-right", 0.5, 0, 0.5, 0.5},
         {"bottom-left", 0, 0.5, 0.5, 0.5},
         {"bottom-right", 0.5, 0.5, 0.5, 0.5}},
        {{"maximize", 0, 0, 1, 1}},
        {{"center", 0.18, 0.16, 0.64, 0.68}},
    };
    for (size_t index = 0; index < kTiles.size(); ++index) {
        auto tile = std::make_shared<uiui::View>();
        tile->setBackgroundColor(ink(ShellPalette::surfaceSubtle));
        tile->layer()->setCornerRadius(9);
        tile->setFrame(
            {kPadding + double(index % 2) * (kTileWidth + kTileGap), kPadding + double(index / 2) * (kTileHeight + kTileGap),
             kTileWidth, kTileHeight}
        );
        popover->addSubview(tile);
        // Half a gap around each pane, and the tile's padding less that around all of them
        const double origin = kPane - kPaneGap / 2, width = kTileWidth - 2 * origin, height = kTileHeight - 2 * origin;
        for (const Pane &pane : kTiles[index]) {
            auto cell = PressableView::create(5);
            cell->setFill({.rest = ink(cellRest), .hovered = ink(ShellPalette::accent), .pressed = ink(accentPressed)});
            cell->setFrame(
                {origin + width * pane.x + kPaneGap / 2, origin + height * pane.y + kPaneGap / 2,
                 width * pane.width - kPaneGap, height * pane.height - kPaneGap}
            );
            const std::string zone = pane.zone;
            cell->onPrimary = [this, zone] { snap(zone); };
            cell->onHover = [this, zone](bool hovered) {
                if (hovered) caption_->setText(zoneLabel(zone));
                else if (caption_->text() == zoneLabel(zone)) caption_->setText(kCaption);
            };
            tile->addSubview(cell);
            cells_.push_back({cell, zone});
        }
    }
    caption_ = makeLabel(12, uiui::FontWeight::Semibold, ShellPalette::inkSecondary, uiui::TextAlignment::Center);
    caption_->setText(kCaption);
    caption_->setFrame({kPadding, Layout::kPopoverHeight - 27, Layout::kPopoverWidth - 2 * kPadding, 18});
    popover->addSubview(caption_);
    addEdge(*popover, 14, Layout::kPopoverWidth, Layout::kPopoverHeight);
    return popover;
}

// ---- Target window ----

void WindowCornerControlsPanel::sync() {
    if (!host_) return;
    const auto *hypr = context_.services.hypr;
    const auto *system = context_.services.system;
    const auto *window = hypr ? hypr->activeWindow() : nullptr;
    const os_services::HyprMonitor *monitor = nullptr;
    if (window) {
        for (const auto &candidate : hypr->monitors()) {
            if (candidate.id == window->monitor) monitor = &candidate;
        }
    }
    std::optional<Rect> live;
    if (enabled_ && monitor && !window->fullscreen) {
        // The last focused window of a workspace that is not on screen may still count as active
        const bool onScreen = window->pinned || window->workspaceId == monitor->activeWorkspace ||
                              (!monitor->specialWorkspace.empty() && window->workspaceName == monitor->specialWorkspace);
        // The part on this output: a column can hang over the edge of the canvas
        const MonitorRect screen = logicalRect(*monitor);
        const double left = std::max(0, window->x - screen.x), top = std::max(0, window->y - screen.y);
        const double right = std::min(screen.width, window->x - screen.x + window->width);
        const double bottom = std::min(screen.height, window->y - screen.y + window->height);
        if (onScreen && right - left >= kMinWidth && bottom - top >= kMinHeight) {
            live = Rect{left, top, right - left, bottom - top};
        }
    }

    left_ = system && system->barPrefs().windowControlsCorner == "left";
    target_ = live ? window->address : "";
    if (expanded_ && openedFor_ != target_) collapse(false);
    if (!live) {
        poll_.stop();
        polling_ = false;
        host_->hide();
        return;
    }
    output_ = monitor->name;
    const MonitorRect screen = logicalRect(*monitor);
    layout_ = CornerControlsLayout::make(*live, {screen.width, screen.height}, left_);
    place();
    updateLayoutIcon();
    host_->show();

    // Tiles only move with an event
    const bool polls = pollSeconds_ > 0 && window->floating;
    if (polls != polling_) {
        polling_ = polls;
        const uiui::wayland::Nanoseconds interval(std::llround(pollSeconds_ * 1e9));
        polls ? poll_.start(interval, interval) : poll_.stop();
    }
}

void WindowCornerControlsPanel::poll() {
    auto *hypr = context_.services.hypr;
    if (!hypr) return;
    hypr->request("j/activewindow", [hypr, alive = deferred_.lifetime()](bool ok, const std::string &reply) {
        const auto json = ok && !alive.expired() ? os_services::Json::parse(reply) : std::nullopt;
        const auto *known = json ? hypr->activeWindow() : nullptr;
        if (!known) return;
        const auto &at = (*json)["at"].items(), &size = (*json)["size"].items();
        if (at.size() != 2 || size.size() != 2 || (*json)["address"].string() != known->address) return;
        // Only a window that moved is worth reading everything again
        if (at[0].integer() != known->x || at[1].integer() != known->y || size[0].integer() != known->width ||
            size[1].integer() != known->height) {
            hypr->update();
        }
    });
}

void WindowCornerControlsPanel::place() {
    auto config = host_->surface().layerConfig();
    config.output = output_;
    config.margins.left = int32_t(std::lround(layout_.surface.x));
    config.margins.top = int32_t(std::lround(layout_.surface.y));
    host_->surface().setLayerConfig(config);

    grip_->setFrame({layout_.strip.x + (layout_.strip.width - 24) / 2, layout_.strip.y + 2, 24, 2});
    // Not setFrame: a reply from Hyprland can arrive while the pill is still growing, and a frame needs an
    // identity transform
    pill_->setBounds({0, 0, layout_.pill.width, layout_.pill.height});
    pill_->setCenter({layout_.pill.x + layout_.pill.width / 2, layout_.pill.y + layout_.pill.height / 2});
    popover_->setFrame(frame(layout_.popover));
    // Windows order on the right, macOS order on the left
    park_->setFrame({left_ ? 36.0 : 2.0, 3, kButtonWidth, kButtonHeight});
    layoutButton_->setFrame({left_ ? 70.0 : 36.0, 3, kButtonWidth, kButtonHeight});
    close_->setFrame({left_ ? 2.0 : 70.0, 3, kButtonWidth, kButtonHeight});
    updateInputRegion();
}

void WindowCornerControlsPanel::updateInputRegion() {
    std::vector<Rect> region;
    if (!expanded_) {
        region = {layout_.strip};
    } else {
        region = {bridge(layout_), layout_.pill};
        if (popoverOpen_) region.insert(region.end(), {popoverBridge(layout_), layout_.popover});
    }
    host_->surface().setInputRegion(std::move(region));
}

// Fills the work area, by whatever means: □ then restores instead of maximizing
bool WindowCornerControlsPanel::isFilled(const os_services::HyprWindow &window) const {
    if (window.maximized) return true;
    for (const auto &monitor : context_.services.hypr->monitors()) {
        if (monitor.id != window.monitor) continue;
        const MonitorRect screen = logicalRect(monitor);
        const double width = screen.width - reserved_.left - reserved_.right;
        const double height = screen.height - reserved_.top - reserved_.bottom;
        return double(window.width) * window.height >= width * height * 0.95;
    }
    return false;
}

void WindowCornerControlsPanel::updateLayoutIcon() {
    const auto *window = context_.services.hypr->window(target_);
    const int filled = window && isFilled(*window) ? 1 : 0;
    if (filled == layoutFilled_) return;
    layoutFilled_ = filled;
    setSymbol(*layoutIcon_, filled ? "square.on.square" : "square", 11, uiui::ImageSymbolWeight::Semibold);
}

// ---- Open and close ----

void WindowCornerControlsPanel::pointerDidMove() {
    hideGrace_.stop();
    if (!expanded_) {
        // The strip can also arrive under a pointer that is already there
        if (armed_ && !target_.empty() && contains(layout_.strip, *root_->pointer)) expand();
        return;
    }
    if (!popoverOpen_) return;
    const bool onLayout = layoutButton_->isHovered() || contains(layout_.popover, *root_->pointer) ||
                          contains(popoverBridge(layout_), *root_->pointer);
    if (onLayout) popoverGrace_.stop();
    else if (!popoverGrace_.isActive()) popoverGrace_.start(kGrace);
}

void WindowCornerControlsPanel::pointerDidLeave() {
    if (!expanded_) {
        armed_ = true;
        return;
    }
    popoverDelay_.stop();
    hideGrace_.start(kGrace);
}

void WindowCornerControlsPanel::expand() {
    expanded_ = true;
    openedFor_ = target_;
    if (auto *hypr = context_.services.hypr) hypr->update(); // it may have been resized since
    updateInputRegion();
    uiui::View::performWithoutAnimation([this] {
        pill_->setTransform(ipr::Transform3D::scale(0.92, 0.92));
    });
    const uiui::AnimationOptions options(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
    uiui::View::animate(0.12, 0, options, [this] {
        pill_->setAlpha(1);
        pill_->setTransform({});
        grip_->setAlpha(0);
    });
}

void WindowCornerControlsPanel::collapse(bool disarm) {
    if (disarm) {
        armed_ = false;
        rearm_.start(kRearm);
    }
    if (!expanded_) return;
    setPopoverOpen(false);
    expanded_ = false;
    openedFor_.clear();
    hideGrace_.stop();
    updateInputRegion();
    for (const auto &button : {park_, layoutButton_, close_}) button->resetInteraction();
    if (close_->onHover) close_->onHover(false);
    const uiui::AnimationOptions options(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
    uiui::View::animate(0.10, 0, options, [this] {
        pill_->setAlpha(0);
        grip_->setAlpha(1);
    });
}

void WindowCornerControlsPanel::setPopoverOpen(bool open) {
    popoverDelay_.stop();
    popoverGrace_.stop();
    if (open == popoverOpen_) return;
    popoverOpen_ = open;
    layoutButton_->setLit(open);
    updateInputRegion();
    if (!open) {
        for (const auto &cell : cells_) cell.view->resetInteraction();
        caption_->setText(kCaption);
    }
    const uiui::AnimationOptions options(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
    uiui::View::animate(open ? 0.14 : 0.10, 0, options, [&] { popover_->setAlpha(open ? 1 : 0); });
}

// ---- Actions ----

// On the window the pill was opened on, then out of the way
void WindowCornerControlsPanel::act(
    const std::function<void(os_services::HyprlandService &, const std::string &)> &action
) {
    const std::string window = openedFor_;
    collapse(true);
    if (auto *hypr = context_.services.hypr; hypr && !window.empty()) action(*hypr, window);
}

void WindowCornerControlsPanel::snap(const std::string &zone) {
    using os_services::SnapZone;
    static constexpr std::pair<std::string_view, SnapZone> kZones[] = {
        {"left", SnapZone::Left},          {"right", SnapZone::Right},
        {"top-left", SnapZone::TopLeft},   {"top-right", SnapZone::TopRight},
        {"bottom-left", SnapZone::BottomLeft}, {"bottom-right", SnapZone::BottomRight},
        {"center", SnapZone::Center},      {"maximize", SnapZone::Maximize},
        {"restore", SnapZone::Restore}};
    for (const auto &[name, value] : kZones) {
        if (name == zone) act([value](auto &hypr, const auto &window) { hypr.snapWindow(value, window); });
    }
}

void WindowCornerControlsPanel::toggleLayout() {
    const auto *window = context_.services.hypr ? context_.services.hypr->window(openedFor_) : nullptr;
    if (!window) return collapse(true);
    // Restoring only undoes a maximize or a snap. A window that fills the screen without either, like a lone
    // tile, would stay as it is: make it small instead.
    if (!isFilled(*window)) snap("maximize");
    else snap(window->maximized ? "restore" : "center");
}

// ---- Panel ----

void WindowCornerControlsPanel::setReserved(os_services::Insets reserved) {
    reserved_ = reserved;
    sync();
}

void WindowCornerControlsPanel::setGeometryPolling(double seconds) {
    pollSeconds_ = std::isfinite(seconds) ? std::max(0.0, seconds) : 0;
    poll_.stop();
    polling_ = false;
    sync();
}

void WindowCornerControlsPanel::setAppearance(bool lightMode) {
    if (host_) host_->setAppearance(lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void WindowCornerControlsPanel::setVisible(bool visible) {
    if (enabled_ == visible) return;
    enabled_ = visible;
    sync();
}

bool WindowCornerControlsPanel::isVisible() const {
    return host_ && host_->isShown();
}

void WindowCornerControlsPanel::shutdown() {
    if (!host_) return;
    if (auto *hypr = context_.services.hypr) {
        hypr->changed.disconnect(changedId_);
        hypr->event.disconnect(eventId_);
    }
    if (auto *system = context_.services.system) system->prefsChanged.disconnect(prefsId_);
    for (auto *timer : {&hideGrace_, &popoverDelay_, &popoverGrace_, &rearm_, &poll_, &settle_}) timer->stop();
    host_.reset();
}

} // namespace os_shell::core
