#include "os_shell/core/window_corner_controls.hpp"

#include "UiUi/Views/HomeGrabber/LumaDodgePillView.h"
#include "os_shell/core/snap_preview_panel.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <utility>

namespace os_shell::core {

namespace {

using namespace std::chrono_literals;
using uiui::View;
using uiui::wayland::Rect;
using uiui::wayland::Size;
using Layout = CornerControlsLayout;
using Snap = os_services::SnapZone;

constexpr int kSurfaceWidth = Layout::kPopoverWidth + 8;
constexpr int kSurfaceHeight = Layout::kPopoverHeight + Layout::kPillHeight + 16;
constexpr int kPark = 0, kLayout = 1, kClose = 2;
constexpr double kSymbol = 14;
constexpr double kGripWidth = 28, kGripHeight = 3, kGripInset = 16;

// Left to right, on either corner: what a button means never depends on the side it is on.
constexpr double kSegments[] = {35, 36, 35};

// 12 | 90 | 8 | 90 | 12. Four pictures of the work area in its real proportions, a line of text below them.
constexpr double kMargin = 12, kPictureGap = 8, kPictureWidth = 90, kPictureHeight = 54, kCaptionTop = 132;
constexpr double kPaneGap = 3, kPaneRadius = 8;

struct Destination {
    const char *key;
    const char *title;
    Snap action;
    int picture;
};

constexpr Destination kDestinations[] = {
    {"left", "왼쪽 절반", Snap::Left, 0},          {"right", "오른쪽 절반", Snap::Right, 0},
    {"top-left", "왼쪽 위", Snap::TopLeft, 1},      {"top-right", "오른쪽 위", Snap::TopRight, 1},
    {"bottom-left", "왼쪽 아래", Snap::BottomLeft, 1}, {"bottom-right", "오른쪽 아래", Snap::BottomRight, 1},
    {"center", "가운데", Snap::Center, 2},          {"maximize", "최대화", Snap::Maximize, 3},
};

ipr::Rect frame(Rect r) { return {r.x, r.y, r.width, r.height}; }

bool contains(Rect r, ipr::Point p) {
    return p.x >= r.x && p.y >= r.y && p.x < r.x + r.width && p.y < r.y + r.height;
}

// `p` in the coordinates of the view's superview
bool holds(const View &view, ipr::Point p) {
    const auto [width, height] = view.bounds().size;
    return contains(Rect{view.center().x - width / 2, view.center().y - height / 2, width, height}, p);
}

double scaleOf(const View &view) {
    const double scale = view.traitCollection().displayScale;
    return scale > 0 ? scale : 1;
}

uiui::AnimationOptions fade() { return {uiui::AnimationCurve::EaseOut, 1, false, false, false, true}; }

const os_services::HyprMonitor *monitorFor(const os_services::HyprlandService &hypr,
                                           const os_services::HyprWindow &window) {
    for (const auto &monitor : hypr.monitors()) {
        if (monitor.id == window.monitor) return &monitor;
    }
    return nullptr;
}

} // namespace

CornerControlsLayout CornerControlsLayout::make(const Rect &window, Size output, bool left) {
    const auto clamp = [](double value, double low, double high) {
        return std::clamp(value, low, std::max(low, high));
    };
    const double edge = left ? window.x : window.x + window.width;
    const double y = clamp(window.y, 0, output.height - kStripHeight);
    const double stripWidth = std::min(double(kStripWidth), window.width);
    const auto aligned = [&](double width, double margin) {
        return clamp(left ? edge + margin : edge - margin - width, margin, output.width - width - margin);
    };
    const double pillY = clamp(y + 6, 4, output.height - kPillHeight - 4);
    const double below = pillY + kPillHeight + 6;
    const bool above = below + kPopoverHeight + 4 > output.height && pillY >= kPopoverHeight + 6;
    const double popY = above ? pillY - 6 - kPopoverHeight : below;
    const double sx = aligned(kSurfaceWidth, 0);
    const double sy = clamp(above ? popY - 4 : y, 0, output.height - kSurfaceHeight);
    return {
        .surface = {sx, sy, kSurfaceWidth, kSurfaceHeight},
        .strip = {aligned(stripWidth, 0) - sx, y - sy, stripWidth, kStripHeight},
        .pill = {aligned(kPillWidth, 4) - sx, pillY - sy, kPillWidth, kPillHeight},
        .popover = {aligned(kPopoverWidth, 4) - sx, popY - sy, kPopoverWidth, kPopoverHeight},
        .above = above,
    };
}

class WindowCornerControlsPanel::RootView final : public uiui::View {
public:
    struct Pane {
        std::shared_ptr<PillButton> button = PillButton::create(kPaneRadius);
        std::string size;
    };

    std::array<std::shared_ptr<PillButton>, 3> controls;
    const std::shared_ptr<View> body = std::make_shared<View>(); // what is on the popover
    const std::shared_ptr<View> screen = std::make_shared<View>(); // under the window in the middle
    const std::shared_ptr<uiui::Label> title = makeLabel(14, uiui::FontWeight::Semibold);
    const std::shared_ptr<uiui::Label> sizeLabel =
        makeLabel(13, uiui::FontWeight::Medium, tone::sub, uiui::TextAlignment::Right);
    std::array<Pane, std::size(kDestinations)> panes;
    std::function<void()> move, leave;
    ipr::Point pointer;
    int highlighted = -1, selected = -1; // under the pointer
    int current = -1;                    // where the window is now
    bool leaves = false;                 // the next collapse is one the pointer walked away from

    void track(uiui::HoverGestureRecognizer &hover) {
        if (hover.state() == uiui::GestureState::Began || hover.state() == uiui::GestureState::Changed) {
            if (const auto point = hover.locationInView(shared_from_this())) {
                pointer = *point;
                move();
            }
        } else {
            leave();
        }
    }

    void lightControl(int key) {
        if (key == highlighted) return;
        highlighted = key;
        for (int i = 0; i < int(controls.size()); ++i) {
            controls[size_t(i)]->setFill(i == key ? PillButton::Fill::Pill : PillButton::Fill::None);
        }
    }

    void select(int index) {
        selected = index;
        const int meant = index >= 0 ? index : current;
        for (int i = 0; i < int(panes.size()); ++i) {
            panes[size_t(i)].button->setFill(i == meant ? PillButton::Fill::Pill : PillButton::Fill::Faint);
        }
        title->setText(meant >= 0 ? kDestinations[meant].title : "창 배치");
        sizeLabel->setText(meant >= 0 ? panes[size_t(meant)].size : "");
    }

    // The pictures are snapZoneRect itself, brought down to a picture's size.
    void draw(const os_services::HyprWindow *window, const MonitorRect &output, os_services::Insets reserved) {
        current = -1;
        const Size size{output.width, output.height};
        const auto area = snapZoneRect("maximize", size, reserved);
        if (!area) return;
        const double scale = std::min(kPictureWidth / area->width, kPictureHeight / area->height);
        const auto snap = [pixels = scaleOf(*this)](double x) { return std::round(x * pixels) / pixels; };
        for (size_t i = 0; i < panes.size(); ++i) {
            const auto &dest = kDestinations[i];
            const auto zone = snapZoneRect(dest.key, size, reserved);
            if (!zone) continue;
            const double cellX = kMargin + (dest.picture % 2) * (kPictureWidth + kPictureGap);
            const double cellY = kMargin + (dest.picture / 2) * (kPictureHeight + kPictureGap);
            const double originX = cellX + (kPictureWidth - area->width * scale) / 2 - area->x * scale;
            const double originY = cellY + (kPictureHeight - area->height * scale) / 2 - area->y * scale;
            const bool leftEdge = zone->x <= area->x, topEdge = zone->y <= area->y;
            const bool rightEdge = zone->x + zone->width >= area->x + area->width;
            const bool bottomEdge = zone->y + zone->height >= area->y + area->height;
            const bool shares = dest.picture < 2;
            const double x0 = snap(originX + zone->x * scale + (shares && !leftEdge ? kPaneGap / 2 : 0));
            const double y0 = snap(originY + zone->y * scale + (shares && !topEdge ? kPaneGap / 2 : 0));
            const double x1 = snap(originX + (zone->x + zone->width) * scale - (shares && !rightEdge ? kPaneGap / 2 : 0));
            const double y1 = snap(originY + (zone->y + zone->height) * scale - (shares && !bottomEdge ? kPaneGap / 2 : 0));
            // The targets meet halfway and reach half the gap around their picture. The center takes all of its own.
            const double midX = originX + (area->x + area->width / 2) * scale, midY = originY + (area->y + area->height / 2) * scale;
            const double reach = kPictureGap / 2;
            const double left = shares && !leftEdge ? midX : cellX - reach, top = shares && !topEdge ? midY : cellY - reach;
            const double right = shares && !rightEdge ? midX : cellX + kPictureWidth + reach;
            const double bottom = shares && !bottomEdge ? midY : cellY + kPictureHeight + reach;
            panes[i].button->setFrame({left, top, right - left, bottom - top});
            panes[i].button->setFillInsets({y0 - top, x0 - left, bottom - y1, right - x1});
            panes[i].size = std::to_string(int(zone->width)) + " × " + std::to_string(int(zone->height));
            const auto near = [](double a, double b) { return std::abs(a - b) <= 2; };
            if (window && near(window->x - output.x, zone->x) && near(window->y - output.y, zone->y) &&
                near(window->width, zone->width) && near(window->height, zone->height)) current = int(i);
            if (dest.picture == 2) {
                screen->setFrame({snap(originX + area->x * scale), snap(originY + area->y * scale),
                                  snap(area->width * scale), snap(area->height * scale)});
                // The words stand under the pictures' own edges
                const double side = snap(originX + area->x * scale);
                title->setFrame({side, kCaptionTop, 96, 20});
                sizeLabel->setFrame({Layout::kPopoverWidth - side - 88, kCaptionTop, 88, 20});
            }
        }
        if (window && window->maximized) current = int(std::size(kDestinations)) - 1;
    }
};

WindowCornerControlsPanel::WindowCornerControlsPanel(ShellContext &context)
    : context_(context), hideGrace_(context.app.loop(), [this] {
          root_->leaves = true;
          collapse(false);
      }),
      popoverDelay_(context.app.loop(), [this] { setPopoverOpen(true); }),
      popoverGrace_(context.app.loop(), [this] { setPopoverOpen(false); }),
      rearm_(context.app.loop(), [this] { armed_ = true; }),
      poll_(context.app.loop(), [this] { poll(); }),
      settle_(context.app.loop(), [this] { sync(); }), deferred_(context.app.loop()) {
    build();
    if (auto *hypr = context.services.hypr) {
        changedId_ = hypr->changed.connect([this] { sync(); });
        eventId_ = hypr->event.connect([this](const auto &name, const auto &) {
            if (name == "closewindow" || name == "changefloatingmode") settle_.start(40ms);
        });
    }
    if (auto *system = context.services.system) prefsId_ = system->prefsChanged.connect([this] { sync(); });
    sync();
}

WindowCornerControlsPanel::~WindowCornerControlsPanel() { shutdown(); }

void WindowCornerControlsPanel::build() {
    auto config = uiui::wayland::panels::windowControls({kSurfaceWidth, kSurfaceHeight});
    config.exclusiveZone = -1;
    host_ = uiui::LinuxHost::createPanel(context_.app, config, context_.makeBackend(), [this] {
        root_ = std::make_shared<RootView>();
        root_->move = [this] { pointerDidMove(); };
        root_->leave = [this] { pointerDidLeave(); };
        auto hover = std::make_shared<PanelHoverRecognizer>();
        hover->addTarget(root_, &RootView::track);
        root_->addGestureRecognizer(hover);

        auto grip = std::make_shared<uiui::LumaDodgePillView>();
        grip->setStyle(uiui::LumaDodgePillStyle::Gray);
        grip->setUserInteractionEnabled(false);
        grip_ = grip;
        root_->addSubview(grip_);

        pill_ = makeCompositorGlassCard(Layout::kPillHeight / 2.0);
        pill_->setHidden(true);
        root_->addSubview(pill_);
        double x = 0;
        const auto control = [&](int key, const char *symbol, std::function<void()> action) {
            auto &button = root_->controls[size_t(key)];
            button = PillButton::create(Layout::kPillHeight / 2.0 - kPillInset);
            button->setFrame({x, 0, kSegments[key], Layout::kPillHeight});
            button->setFillInsets({kPillInset, kPillInset, kPillInset, kPillInset});
            button->setImage(symbolImage(symbol, kSymbol));
            button->onPrimary = std::move(action);
            pill_->content()->addSubview(button);
            x += kSegments[key];
        };
        control(kPark, "minus", [this] {
            act([](auto &hypr, const auto &address) { hypr.parkToBubble(address); });
        });
        control(kLayout, "square", [this] { toggleLayout(); });
        control(kClose, "xmark", [this] {
            act([](auto &hypr, const auto &address) { hypr.closeWindow(address); });
        });
        buildPopover();
        auto controller = std::make_shared<uiui::ViewController>();
        controller->setView(root_);
        return controller;
    });
    enableHover(*host_);
    host_->surface().setCursor(uiui::wayland::CursorShape::Pointer);
    host_->setAdaptiveAppearance(true);
    setAppearance(context_.isLight());
}

void WindowCornerControlsPanel::buildPopover() {
    popover_ = makeCompositorGlassCard(20);
    popover_->setHidden(true);
    root_->addSubview(popover_);
    const auto &body = root_->body;
    body->setFrame({0, 0, Layout::kPopoverWidth, Layout::kPopoverHeight});
    popover_->content()->addSubview(body);
    root_->screen->setUserInteractionEnabled(false);
    root_->screen->setBackgroundColor(ink(tone::faint));
    root_->screen->layer()->setCornerRadius(kPaneRadius);
    root_->screen->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    body->addSubview(root_->screen);
    for (size_t i = 0; i < std::size(kDestinations); ++i) {
        const auto &button = root_->panes[i].button;
        button->onPrimary = [this, key = kDestinations[i].key] { snap(key); };
        body->addSubview(button);
    }
    body->addSubview(root_->title);
    body->addSubview(root_->sizeLabel);
}

void WindowCornerControlsPanel::sync() {
    if (!host_) return;
    const auto *hypr = context_.services.hypr;
    const auto *window = enabled_ && hypr ? hypr->activeWindow() : nullptr;
    const auto *monitor = window && !window->fullscreen ? monitorFor(*hypr, *window) : nullptr;
    std::optional<Rect> visible;
    Size screen{};
    if (monitor && (window->pinned || window->workspaceId == monitor->activeWorkspace ||
                    (!monitor->specialWorkspace.empty() && window->workspaceName == monitor->specialWorkspace))) {
        const auto output = logicalRect(*monitor);
        screen = {output.width, output.height};
        const double x = window->x - output.x, y = window->y - output.y;
        const double left = std::max(x, 0.), top = std::max(y, 0.);
        const double width = std::min(x + window->width, double(screen.width)) - left;
        const double height = std::min(y + window->height, double(screen.height)) - top;
        if (width >= Layout::kPillWidth + 8 && height >= Layout::kPillHeight + 6 &&
            screen.width >= kSurfaceWidth && screen.height >= kSurfaceHeight) {
            visible = {left, top, width, height};
        }
    }
    const bool shouldPoll = visible && window->floating && pollSeconds_ > 0;
    if (shouldPoll != polling_) {
        polling_ = shouldPoll;
        if (polling_) {
            const uiui::wayland::Nanoseconds interval(std::llround(pollSeconds_ * 1e9));
            poll_.start(interval, interval);
        } else {
            poll_.stop();
        }
    }
    if (!visible) {
        collapse(false);
        target_.clear();
        host_->hide();
        return;
    }

    const auto *system = context_.services.system;
    const bool left = system && system->barPrefs().windowControlsCorner == "left";
    const auto next = Layout::make(*visible, screen, left);
    const bool moved = !isVisible() || next != layout_ || output_ != monitor->name || left_ != left;
    if (moved || target_ != window->address) collapse(false);
    target_ = window->address;
    output_ = monitor->name;
    left_ = left;
    layout_ = next;
    if (moved) place();
    updateLayoutIcon();
    host_->show();
}

void WindowCornerControlsPanel::poll() {
    auto *hypr = context_.services.hypr;
    if (!hypr || !polling_) return;
    hypr->request("j/activewindow", [hypr, alive = deferred_.lifetime()](bool ok, const std::string &text) {
        if (!ok || alive.expired()) return;
        const auto snapshot = os_services::Json::parse(text);
        const auto *window = hypr->activeWindow();
        if (!snapshot || !window) return;
        const auto &at = (*snapshot)["at"].items();
        const auto &size = (*snapshot)["size"].items();
        if ((*snapshot)["address"].string() != window->address ||
            (at.size() == 2 && (at[0].integer() != window->x || at[1].integer() != window->y)) ||
            (size.size() == 2 && (size[0].integer() != window->width || size[1].integer() != window->height))) {
            hypr->update();
        }
    });
}

void WindowCornerControlsPanel::place() {
    auto config = host_->surface().layerConfig();
    config.output = output_;
    config.margins.left = int(std::lround(layout_.surface.x));
    config.margins.top = int(std::lround(layout_.surface.y));
    host_->surface().setLayerConfig(std::move(config));
    const auto &strip = layout_.strip;
    const double gripX = left_ ? strip.x + kGripInset : strip.x + strip.width - kGripInset - kGripWidth;
    grip_->setFrame({gripX, strip.y + std::floor((strip.height - kGripHeight) / 2), kGripWidth, kGripHeight});
    pill_->setFrame(frame(layout_.pill));
    popover_->setFrame(frame(layout_.popover));
    updateInputRegion();
}

void WindowCornerControlsPanel::updateInputRegion() {
    std::vector<Rect> region{layout_.strip};
    const auto &pill = layout_.pill;
    if (expanded_) region.push_back(pill);
    if (popoverOpen_) {
        region.push_back(layout_.popover);
        region.push_back({pill.x, layout_.above ? pill.y - 6 : pill.y + pill.height, pill.width, 6});
    }
    host_->surface().setInputRegion(std::move(region));
}

bool WindowCornerControlsPanel::isFilled(const os_services::HyprWindow &window) const {
    if (window.maximized) return true;
    const auto *monitor = monitorFor(*context_.services.hypr, window);
    if (!monitor) return false;
    const auto screen = logicalRect(*monitor);
    return window.x <= screen.x + reserved_.left + 2 && window.y <= screen.y + reserved_.top + 2 &&
           window.x + window.width >= screen.x + screen.width - reserved_.right - 2 &&
           window.y + window.height >= screen.y + screen.height - reserved_.bottom - 2;
}

void WindowCornerControlsPanel::updateLayoutIcon() {
    const auto *hypr = context_.services.hypr;
    const auto *window = hypr ? hypr->window(target_) : nullptr;
    const int filled = window && isFilled(*window);
    if (!root_ || filled == layoutFilled_) return;
    layoutFilled_ = filled;
    root_->controls[kLayout]->setImage(symbolImage(filled ? "square.on.square" : "square", kSymbol));
}

void WindowCornerControlsPanel::pointerDidMove() {
    if (!armed_ || !isVisible() || target_.empty()) return;
    hideGrace_.stop();
    if (!expanded_) expand();
    const auto point = root_->pointer;
    int key = -1;
    if (contains(layout_.pill, point)) {
        for (int i = 0; i < int(root_->controls.size()); ++i) {
            if (holds(*root_->controls[size_t(i)], {point.x - layout_.pill.x, point.y - layout_.pill.y})) key = i;
        }
    }
    const bool inMenu = popoverOpen_ && contains(layout_.popover, point);
    root_->lightControl(inMenu ? kLayout : key);
    if (key == kLayout) {
        popoverGrace_.stop();
        if (!popoverOpen_ && !popoverDelay_.isActive()) popoverDelay_.start(260ms);
    } else {
        popoverDelay_.stop();
        if (inMenu) popoverGrace_.stop();
        else if (popoverOpen_ && !popoverGrace_.isActive()) popoverGrace_.start(240ms);
    }
    if (!popoverOpen_) return;
    int index = -1;
    if (inMenu) {
        const ipr::Point local{point.x - layout_.popover.x, point.y - layout_.popover.y};
        for (size_t i = 0; i < std::size(kDestinations); ++i) {
            if (holds(*root_->panes[i].button, local)) index = int(i);
        }
    }
    if (index != root_->selected) root_->select(index);
}

void WindowCornerControlsPanel::pointerDidLeave() {
    if (!expanded_) return;
    popoverDelay_.stop();
    hideGrace_.start(180ms);
}

void WindowCornerControlsPanel::expand() {
    expanded_ = true;
    openedFor_ = target_;
    grip_->setHidden(true);
    popover_->setHidden(true); // it may still be fading from the last time
    pill_->setHidden(false);
    View::performWithoutAnimation([&] { pill_->setAlpha(0); });
    View::animate(.14, 0, fade(), [&] { pill_->setAlpha(1); });
    updateInputRegion();
    if (auto *hypr = context_.services.hypr) hypr->update();
}

void WindowCornerControlsPanel::collapse(bool disarm) {
    hideGrace_.stop();
    popoverDelay_.stop();
    popoverGrace_.stop();
    if (disarm) {
        // A second click in the same location must never reach the next window.
        armed_ = false;
        rearm_.start(400ms);
    }
    const bool fades = std::exchange(root_->leaves, false);
    if (!expanded_) return;
    const bool popoverWasOpen = popoverOpen_;
    expanded_ = false;
    popoverOpen_ = false;
    openedFor_.clear();
    root_->lightControl(-1);
    for (const auto &button : root_->controls) button->cancelTouchTracking();
    for (const auto &pane : root_->panes) pane.button->cancelTouchTracking();
    grip_->setHidden(false);
    updateInputRegion();
    if (!fades) {
        popover_->setHidden(true);
        pill_->setHidden(true);
        return;
    }
    // Walked away from: it takes no more input and is gone in a moment, unless the pointer is back before that
    View::animate(.11, 0, fade(), [&] {
        pill_->setAlpha(0);
        if (popoverWasOpen) popover_->setAlpha(0);
    }, [this, alive = deferred_.lifetime()](bool) {
        if (alive.expired() || !root_ || expanded_) return;
        popover_->setHidden(true);
        pill_->setHidden(true);
    });
}

void WindowCornerControlsPanel::setPopoverOpen(bool open) {
    if (!expanded_ || popoverOpen_ == open) return;
    popoverOpen_ = open;
    if (open) {
        const auto *hypr = context_.services.hypr;
        const auto *window = hypr ? hypr->window(openedFor_) : nullptr;
        const auto *monitor = window ? monitorFor(*hypr, *window) : nullptr;
        if (monitor) root_->draw(window, logicalRect(*monitor), reserved_);
        root_->select(-1);
        popover_->setHidden(false);
        View::performWithoutAnimation([&] {
            popover_->setAlpha(0);
            root_->body->setTransform(ipr::Transform3D::translation(0, layout_.above ? 4 : -4));
        });
        View::animate(.14, 0, fade(), [&] {
            popover_->setAlpha(1);
            root_->body->setTransform({});
        });
    } else {
        for (const auto &pane : root_->panes) pane.button->cancelTouchTracking();
        popover_->setHidden(true);
    }
    updateInputRegion();
}

void WindowCornerControlsPanel::act(
    const std::function<void(os_services::HyprlandService &, const std::string &)> &action) {
    if (!expanded_ || openedFor_.empty()) return;
    deferred_.post([this, address = openedFor_, action] {
        if (!host_ || !expanded_ || address != openedFor_) return;
        auto *hypr = context_.services.hypr;
        const auto *active = hypr ? hypr->activeWindow() : nullptr;
        collapse(true);
        if (active && active->address == address) action(*hypr, address);
    });
}

void WindowCornerControlsPanel::snap(const std::string &zone) {
    for (const auto &dest : kDestinations) {
        if (zone == dest.key) {
            act([action = dest.action](auto &hypr, const auto &address) { hypr.snapWindow(action, address); });
            return;
        }
    }
}

void WindowCornerControlsPanel::toggleLayout() {
    const auto *hypr = context_.services.hypr;
    const auto *window = hypr ? hypr->window(openedFor_) : nullptr;
    if (!window) return collapse(true);
    // A lone tile can already span the work area without a maximized state to undo.
    const auto action = window->maximized ? Snap::Restore : isFilled(*window) ? Snap::Center : Snap::Maximize;
    act([action](auto &service, const auto &address) { service.snapWindow(action, address); });
}

void WindowCornerControlsPanel::setReserved(os_services::Insets insets) {
    reserved_ = insets;
    if (isVisible()) updateLayoutIcon();
}

void WindowCornerControlsPanel::setGeometryPolling(double seconds) {
    poll_.stop();
    polling_ = false;
    pollSeconds_ = std::isfinite(seconds) ? std::max(0., seconds) : 0;
    sync();
}

void WindowCornerControlsPanel::setAppearance(bool light) {
    if (host_) host_->setAppearance(light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void WindowCornerControlsPanel::setVisible(bool visible) {
    if (visible == enabled_) return;
    enabled_ = visible;
    sync();
}

bool WindowCornerControlsPanel::isVisible() const { return host_ && host_->isShown(); }

void WindowCornerControlsPanel::shutdown() {
    if (!host_) return;
    if (auto *hypr = context_.services.hypr) {
        hypr->changed.disconnect(changedId_);
        hypr->event.disconnect(eventId_);
    }
    if (auto *system = context_.services.system) system->prefsChanged.disconnect(prefsId_);
    collapse(false);
    host_->hide();
    for (auto *timer : {&hideGrace_, &popoverDelay_, &popoverGrace_, &rearm_, &poll_, &settle_}) timer->stop();
    host_.reset();
    root_.reset();
}

} // namespace os_shell::core
