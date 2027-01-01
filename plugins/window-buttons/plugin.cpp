// window-buttons.so for Hyprland 0.57.2: minimize, maximize and close work in every window.
//
//   Apps with a titlebar of their own  Their minimize button works. Hyprland drops the request, and tells apps that
//                                      it can't be done, so GTK 4 grays the button out.
//   Apps that leave it to the system   (kitty, alacritty, X11 programs ...) get a titlebar here. Which ones is what
//                                      they themselves ask for, through xdg-decoration, KDE's protocol or Motif hints.
//
// Minimizing is only announced, as "window.minimize": the Lua config decides what it means.
//
// Lua: hl.plugin.window_buttons.configure({ background, foreground = "#rrggbb", font = "...", side = "right" | "left" })
//      hl.plugin.window_buttons.inset("0x...")   height of the titlebar above that window, 0 without one
//
// Unloading: nothing of ours may stay behind. Decorations, listeners and the one function hook go in PLUGIN_EXIT, and
// no code of ours is ever handed to an object or a queue that outlives it.
#include "titlebar.hpp"

#include <algorithm>
#include <any>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include <wayland-server-core.h>
// Two things Hyprland keeps to itself: the wl_resource of a toplevel, and which decoration a window asked for
#define private public
#include <kde-server-decoration.hpp>
#include <src/desktop/view/window/X11Backend.hpp>
#include <src/protocols/ServerDecorationKDE.hpp>
#include <src/protocols/XDGDecoration.hpp>
#include <src/protocols/XDGShell.hpp>
#include <src/xwayland/XWayland.hpp>
#include <xdg-decoration-unstable-v1.hpp>
#include <wlr-layer-shell-unstable-v1.hpp>
#include <xdg-shell.hpp>
#undef private

#include <src/Compositor.hpp>
#include <src/config/ConfigValue.hpp>
#include <src/desktop/state/FocusState.hpp>
#include <src/desktop/state/ViewHitTester.hpp>
#include <src/desktop/state/ViewState.hpp>
#include <src/desktop/state/WindowState.hpp>
#include <src/desktop/view/window/Window.hpp>
#include <src/desktop/view/window/WindowPresentation.hpp>
#include <src/event/EventBus.hpp>
#include <src/layout/LayoutManager.hpp>
#include <src/layout/supplementary/DragController.hpp>
#include <src/layout/target/Target.hpp>
#include <src/managers/SeatManager.hpp>
#include <src/managers/SessionLockManager.hpp>
#include <src/managers/fullscreen/FullscreenController.hpp>
#include <src/managers/input/InputManager.hpp>
#include <src/plugins/PluginAPI.hpp>
#include <src/pointer/cursor/CursorShapeOverrideController.hpp>
#include <src/protocols/core/Compositor.hpp>
#include <src/render/GLRenderer.hpp>
#include <src/render/Renderer.hpp>
#include <src/render/WindowRenderPresentation.hpp>
#include <src/render/gl/GLElementRenderer.hpp>
#include <src/render/pass/RectPassElement.hpp>
#include <src/render/pass/TexPassElement.hpp>
#include <src/state/MonitorState.hpp>

#include <lua.hpp>

namespace {

using namespace Desktop::View;
using titlebar::Button;
using titlebar::kHeight;

constexpr uint32_t kLeftButton = 272;
constexpr double kDragStart = 4, kDoubleClickApart = 5;
constexpr auto kDoubleClick = std::chrono::milliseconds(400);

HANDLE plugin = nullptr;

bool fullscreen(const PHLWINDOW &w) { return Fullscreen::controller()->getFullscreenModes(w).internal == Fullscreen::FSMODE_FULLSCREEN; }
bool maximized(const PHLWINDOW &w) { return Fullscreen::controller()->getFullscreenModes(w).internal == Fullscreen::FSMODE_MAXIMIZED; }
void announceMinimize(const PHLWINDOW &w) { Event::bus()->m_events.window.minimize.emit(w, true); }

// ---- the titlebar ----------------------------------------------------------------------------------------------------

struct Pictures { // everything a drawn frame needs, shared with the frame
    CBox bar, title, buttons; // pixels on the monitor
    titlebar::Color background;
    SP<Render::ITexture> titleTexture, buttonsTexture;
    float round = 0, roundingPower = 2, alpha = 1;
};

class BarElement : public IPassElement {
  public:
    explicit BarElement(Pictures pictures) : m_(std::move(pictures)) {}
    std::vector<UP<IPassElement>> draw(Render::CRenderContext &ctx) override {
        std::vector<UP<IPassElement>> out;
        CRectPassElement::SRectData ground;
        ground.color = CHyprColor(m_.background.r, m_.background.g, m_.background.b, m_.alpha);
        ground.box = m_.bar; // rounded on top only: the lower corners are clipped away
        ground.box.h += std::ceil(m_.round) + 1;
        ground.round = static_cast<int>(m_.round);
        ground.roundingPower = m_.roundingPower;
        ground.clipBox = m_.bar;
        ctx.m_data.renderModif.applyToBox(ground.clipBox);
        out.push_back(makeUnique<CRectPassElement>(ground));
        const auto picture = [&](const SP<Render::ITexture> &texture, const CBox &box) {
            if (!texture || !texture->ok()) return;
            CTexPassElement::SRenderData data;
            data.tex = texture;
            data.box = box;
            data.a = m_.alpha;
            out.push_back(makeUnique<CTexPassElement>(std::move(data)));
        };
        picture(m_.titleTexture, m_.title);
        picture(m_.buttonsTexture, m_.buttons);
        return out;
    }
    bool needsLiveBlur(Render::CRenderContext &) override { return false; }
    bool needsPrecomputeBlur(Render::CRenderContext &) override { return false; }
    const char *passName() override { return "WindowButtonsTitlebar"; }
    ePassElementType type() override { return EK_CUSTOM; }
    std::optional<CBox> boundingBox(Render::CRenderContext &ctx) override { return logical(ctx, m_.bar); }
    CRegion opaqueRegion(Render::CRenderContext &ctx) override {
        if (m_.alpha < 1) return {};
        CBox solid = m_.bar;
        solid.y += std::ceil(m_.round) + 1;
        solid.h -= std::ceil(m_.round) + 1;
        CBox box = logical(ctx, solid);
        return solid.h > 2 ? CRegion(box.expand(-1)) : CRegion{};
    }

  private:
    static CBox logical(Render::CRenderContext &ctx, const CBox &box) { return box.copy().scale(1.F / ctx.m_data.pMonitor->m_scale).round(); }
    Pictures m_;
};

class Titlebar : public IHyprWindowDecoration {
  public:
    explicit Titlebar(const PHLWINDOW &window) : IHyprWindowDecoration(window), window(window) {}

    SDecorationPositioningInfo getPositioningInfo() override {
        SDecorationPositioningInfo info;
        info.policy = DECORATION_POSITION_STICKY;
        info.edges = DECORATION_EDGE_TOP;
        info.priority = 10005; // before the border, which then goes around both
        info.reserved = true;
        info.desiredExtents = {{0, shown() ? kHeight : 0}, {0, 0}};
        return info;
    }
    void onPositioningReply(const SDecorationPositioningReply &reply) override { m_assigned = reply.assignedGeometry; }
    eDecorationType getDecorationType() override { return DECORATION_CUSTOM; }
    eDecorationLayer getDecorationLayer() override { return DECORATION_LAYER_UNDER; }
    uint64_t getDecorationFlags() override { return DECORATION_ALLOWS_MOUSE_INPUT | DECORATION_PART_OF_MAIN_WINDOW; }
    std::string getDisplayName() override { return "Titlebar"; }
    void updateWindow(PHLWINDOW) override {}
    void damageEntire() override {
        const auto w = window.lock();
        // A title that changes on another workspace or in a hidden tab is no reason to draw
        if (validMapped(w) && shown() && !w->isHidden() && g_pHyprRenderer->shouldRenderWindow(w)) g_pHyprRenderer->damageBox(global(w->presentation().renderPresentation()).expand(1));
    }
    void draw(Render::CRenderContext &ctx, PHLMONITOR monitor, const float &a, const Render::SWindowRenderPresentation &presentation) override;
    bool onInputOnDeco(eInputType type, const Vector2D &at, std::any data) override;

    bool shown() const { return !window.expired() && !fullscreen(window.lock()); }
    CBox box() const { // where it is now, workspace animations aside
        const auto w = window.lock();
        const CBox surface = w->getWindowMainSurfaceBox();
        return {surface.x, surface.y - kHeight, surface.w, kHeight};
    }
    CBox global(const Render::SWindowRenderPresentation &p) const { return box().translate(p.workspaceOffset + p.floatingOffset); }
    void hover(Button button) {
        if (button == state.hovered) return;
        state.hovered = button;
        damageEntire();
    }
    void press(const Vector2D &local, bool touch);
    void release(const Vector2D &local);
    void drag(const Vector2D &at);
    void letGo() {
        dragFrom.reset();
        if (state.pressed == Button::none) return;
        state.pressed = Button::none;
        damageEntire();
    }

    PHLWINDOWREF window;
    titlebar::State state;
    std::optional<Vector2D> dragFrom; // pressed on the empty part, not moved yet
    bool settled = false;             // the window has had its chance to make room for the bar...
    bool tookRoom = false;            // ...and did
    bool gone = false;                // unmapped: the bar only stays for the picture that fades out

  private:
    void refresh(double width, double scale);

    CBox m_assigned;
    std::chrono::steady_clock::time_point m_lastPress{};
    Vector2D m_lastPressAt;
    // What the textures show
    struct Drawn {
        titlebar::Look look;
        titlebar::State state;
        std::string title;
        double width = 0, scale = 0;
    };
    std::optional<Drawn> m_drawn;
    SP<Render::ITexture> m_title, m_buttons;
};

// ---- the plugin ------------------------------------------------------------------------------------------------------

struct Plugin {
    Plugin();
    ~Plugin();

    Titlebar *of(const CWindow *w) const {
        const auto it = bars.find(w);
        return it == bars.end() || it->second->window.expired() ? nullptr : it->second.get();
    }
    void consider(const PHLWINDOW &w, bool opened = false); // gives or takes the titlebar
    void configure(const titlebar::Look &wanted);
    void start(const PHLWINDOW &w) { watch(w), consider(w); }

    titlebar::Look look;
    std::unordered_map<const CWindow *, SP<Titlebar>> bars;
    titlebar::Taken taken;
    CFunctionHook *textures = nullptr;

  private:
    void watch(const PHLWINDOW &w);
    void forget(const CWindow *w);
    void add(const PHLWINDOW &w, bool opened);
    SP<Titlebar> detach(const PHLWINDOW &w);
    void remove(const PHLWINDOW &w);
    void settle(const PHLWINDOW &w, Titlebar &bar);
    void letGo();
    void moved();
    void clicked(const IPointer::SButtonEvent &e, Event::SCallbackInfo &info);
    void touched(const ITouch::SDownEvent &e, Event::SCallbackInfo &info);
    PHLWINDOW top(const Vector2D &at) const;

    std::vector<CHyprSignalListener> m_listeners;
    std::unordered_map<const CWindow *, CHyprSignalListener> m_requests;
    WP<Titlebar> m_touch; // took a finger down, and wants it up
    PHLMONITORREF m_touchOn;
    int32_t m_finger = 0;
    Vector2D m_touchAt;
    bool m_busy = false, m_edge = false;
};
std::unique_ptr<Plugin> host;

// ---- which windows ---------------------------------------------------------------------------------------------------

SP<CXDGToplevelResource> toplevelOf(const PHLWINDOW &w) {
    for (const auto &t : PROTO::xdgShell->m_toplevels)
        if (t && t->m_window.get() == w.get()) return t;
    return nullptr;
}

// X11 apps with their own titlebar say so in the Motif hints, which Hyprland does not read.
// The same kind of short question Hyprland asks Xwayland for every other property.
bool drawsItsOwnX11(const PHLWINDOW &w) {
#ifndef NO_XWAYLAND
    const auto surface = static_cast<Desktop::View::CX11Backend &>(w->backend()).m_xwaylandSurface.lock();
    auto *x = g_pXWayland && g_pXWayland->m_wm ? g_pXWayland->m_wm->getConnection() : nullptr;
    const auto atom = HYPRATOMS.find("_MOTIF_WM_HINTS");
    if (!surface || !x || xcb_connection_has_error(x) || atom == HYPRATOMS.end() || !atom->second) return false;
    const auto cookie = xcb_get_property(x, 0, surface->m_xID, atom->second, XCB_ATOM_ANY, 0, 5);
    const std::unique_ptr<xcb_get_property_reply_t, decltype(&free)> reply{xcb_get_property_reply(x, cookie, nullptr), &free};
    if (!reply || reply->format != 32 || xcb_get_property_value_length(reply.get()) < 12) return false;
    const auto *hints = static_cast<const uint32_t *>(xcb_get_property_value(reply.get())); // flags, functions, decorations
    constexpr uint32_t HAS_DECORATIONS = 1 << 1, ALL = 1 << 0, TITLE = 1 << 3;
    return (hints[0] & HAS_DECORATIONS) && !(hints[2] & (ALL | TITLE));
#else
    return false;
#endif
}

// Hyprland answers every request with "server side", also those of apps that go on drawing their own titlebar. What
// they asked for is what tells them apart. Asking for nothing: with xdg-decoration that leaves it to the server,
// without any protocol the app is on its own.
bool leavesItToUs(const PHLWINDOW &w) {
    if (w->backend().isX11()) return !drawsItsOwnX11(w);
    const auto toplevel = toplevelOf(w);
    if (!toplevel || !toplevel->m_resource) return false;
    const auto surface = w->backend().surface();
    bool asked = false;
    for (const auto &kde : PROTO::serverDecorationKDE->m_decos) {
        if (kde->m_surf != surface) continue;
        // Its own bar, whatever the toolkit underneath says over the other protocol
        if (kde->m_mostRecentlyRequested == ORG_KDE_KWIN_SERVER_DECORATION_MANAGER_MODE_CLIENT) return false;
        asked |= kde->m_mostRecentlyRequested == ORG_KDE_KWIN_SERVER_DECORATION_MANAGER_MODE_SERVER;
    }
    const auto &xdg = PROTO::xdgDecoration->m_decorations;
    if (const auto it = xdg.find(toplevel->m_resource->resource()); it != xdg.end())
        return it->second->mostRecentlyRequested != ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
    return asked;
}

bool wantsTitlebar(const PHLWINDOW &w, bool hasOne) {
    if (!validMapped(w)) return false;
    const auto traits = w->backend().traits();
    if (traits.overrideRedirect || traits.modal || traits.transient || traits.suggestsNoBorder || w->backend().parent()) return false;
    if (!hasOne && (w->m_state & WINDOW_STATE_PINNED)) return false; // picture in picture opens pinned
    if (!w->m_ruleApplicator->decorate().valueOrDefault() || w->getContentType() == NContentType::CONTENT_TYPE_GAME) return false;
    return leavesItToUs(w);
}

bool fixedSize(const PHLWINDOW &w) {
    const auto least = w->minSize(), most = w->maxSize();
    return least && most && most->y > 1 && least->y >= most->y;
}

// ---- minimize in apps' own titlebars -----------------------------------------------------------------------------------

// The list goes out again as a whole, and takes effect with the next configure
void tellCapabilities(const PHLWINDOW &w, bool minimize) {
    const auto toplevel = w->backend().isX11() ? nullptr : toplevelOf(w);
    if (!toplevel || !toplevel->m_resource || toplevel->m_resource->version() < 5) return;
    wl_array all;
    wl_array_init(&all);
    const auto add = [&all](uint32_t what) {
        if (auto *p = static_cast<uint32_t *>(wl_array_add(&all, sizeof what))) *p = what;
    };
    add(XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN);
    add(XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE);
    if (minimize) add(XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE);
    toplevel->m_resource->sendWmCapabilities(&all);
    wl_array_release(&all);
    if (const auto owner = toplevel->m_owner.lock(); owner && !owner->m_initialCommit) owner->scheduleConfigure();
}

void Plugin::watch(const PHLWINDOW &w) {
    if (!w || m_requests.contains(w.get())) return;
    tellCapabilities(w, true);
    m_requests[w.get()] = w->backend().m_events.stateRequest.listen([ref = PHLWINDOWREF(w)](const SBackendStateRequest &request) {
        if (const auto w = ref.lock(); request.minimized.value_or(false) && validMapped(w)) announceMinimize(w);
    });
}

// ---- giving and taking titlebars ---------------------------------------------------------------------------------------

void Plugin::consider(const PHLWINDOW &w, bool opened) {
    if (!w || m_busy) return; // giving a window its bar resizes it, which is news as well
    m_busy = true;
    auto *bar = of(w.get());
    if (bar && bar->gone) { // on its way out nothing changes any more
    } else if (wantsTitlebar(w, bar)) {
        if (!bar) add(w, opened);
        else settle(w, *bar);
    } else if (bar) remove(w);
    m_busy = false;
}

void Plugin::add(const PHLWINDOW &w, bool opened) {
    // Not through HyprlandAPI: that keeps the address of every bar there ever was, and on unloading removes whatever
    // decoration lives there by then.
    const auto bar = makeShared<Titlebar>(w);
    bars[w.get()] = bar;
    w->presentation().addDecoration(bar);
    // The window keeps the space it has, bar included. One that just opened at a size of its own keeps that size.
    const bool ownSize = fixedSize(w) || (opened && w->isFloating() && !w->m_ruleApplicator->static_.size.has_value());
    if (!ownSize) return settle(w, *bar);
    bar->settled = bar->tookRoom = true;
    if (!w->isFloating() || Fullscreen::controller()->isFullscreen(w)) return;
    CBox box = w->layoutTarget()->position();
    box.y += kHeight / 2.0;
    if (const auto m = w->m_monitor.lock()) box.y = std::max(box.y, m->m_position.y + kHeight);
    g_layoutManager->setTargetGeom(box.round(), w->layoutTarget());
}

// Tiled and maximized windows are placed around their bar by Hyprland itself
void Plugin::settle(const PHLWINDOW &w, Titlebar &bar) {
    if (bar.settled || !w->isFloating() || Fullscreen::controller()->isFullscreen(w)) return;
    bar.settled = true;
    CBox box = w->layoutTarget()->position();
    if (box.h <= kHeight * 2) return;
    bar.tookRoom = true;
    box.y += kHeight;
    box.h -= kHeight;
    g_layoutManager->setTargetGeom(box, w->layoutTarget());
}

SP<Titlebar> Plugin::detach(const PHLWINDOW &w) {
    const auto it = bars.find(w.get());
    if (it == bars.end()) return nullptr;
    const auto bar = it->second;
    bar->damageEntire();
    bars.erase(it);
    w->presentation().removeDecoration(bar.get());
    return bar;
}

void Plugin::remove(const PHLWINDOW &w) {
    const auto bar = detach(w);
    if (!bar || !validMapped(w) || !bar->tookRoom || !w->isFloating() || Fullscreen::controller()->isFullscreen(w) || fixedSize(w)) return;
    CBox box = w->layoutTarget()->position();
    box.y -= kHeight;
    box.h += kHeight;
    g_layoutManager->setTargetGeom(box, w->layoutTarget());
}

void Plugin::forget(const CWindow *w) {
    m_requests.erase(w);
    bars.erase(w);
}

// ---- drawing ---------------------------------------------------------------------------------------------------------

void Titlebar::refresh(double width, double scale) {
    const auto w = window.lock();
    // The window can leave the cursor behind, which is no movement of the cursor
    if (state.pressed == Button::none && !box().containsPoint(g_pInputManager->getMouseCoordsInternal())) state.hovered = Button::none;
    state.focused = Desktop::focusState()->window() == w;
    state.maximized = maximized(w);
    Drawn now{host->look, state, w->metadata().title(), width, scale};
    const bool all = !m_drawn || m_drawn->look != now.look || m_drawn->scale != scale;
    const auto block = [](double width) { return std::min(width, titlebar::kBlock); };
    const auto texture = [](cairo_surface_t *picture) {
        auto made = g_pHyprRenderer->createTexture(picture);
        cairo_surface_destroy(picture);
        return made;
    };
    if (all || m_drawn->state != now.state || block(m_drawn->width) != block(width)) m_buttons = texture(titlebar::drawButtons(now.look, state, scale, width));
    if (all || m_drawn->title != now.title || m_drawn->width != width || m_drawn->state.focused != state.focused) {
        const auto room = titlebar::titleWidth(width);
        m_title = room && !now.title.empty() ? texture(titlebar::drawTitle(now.look, now.title, state.focused, *room, scale)) : nullptr;
    }
    m_drawn = std::move(now);
}

void Titlebar::draw(Render::CRenderContext &ctx, PHLMONITOR monitor, const float &a, const Render::SWindowRenderPresentation &presentation) {
    const auto w = window.lock();
    if (!host || !validMapped(w) || !shown()) return;
    const double scale = monitor->m_scale;
    const CBox at = global(presentation).translate(-monitor->m_position);
    if (at.w < 1 || m_assigned.empty()) return;
    refresh(at.w, scale);
    // The lower edge is where Hyprland puts the window's first row of pixels
    CBox surface = CBox{at.x, at.y + at.h, at.w, 100}.scale(scale).round();
    const double top = std::round(at.y * scale);
    Pictures p;
    p.bar = {surface.x, top, surface.w, surface.y - top};
    p.background = host->look.background;
    p.round = std::max(0.F, std::round(w->presentation().rounding() * static_cast<float>(scale)) - 1); // as Hyprland rounds windows
    p.roundingPower = w->presentation().roundingPower();
    p.alpha = a;
    p.buttonsTexture = m_buttons;
    if (m_buttons) {
        const auto size = m_buttons->m_size;
        p.buttons = {host->look.left ? p.bar.x : p.bar.x + p.bar.w - size.x, p.bar.y, size.x, size.y};
    }
    p.titleTexture = m_title;
    if (m_title) {
        const auto size = m_title->m_size;
        p.title = {std::round(p.bar.x + (p.bar.w - size.x) / 2), std::round(p.bar.y + (p.bar.h - size.y) / 2), size.x, size.y};
    }
    Render::IHyprRenderer::addPassElement(ctx, makeUnique<BarElement>(std::move(p)));
}

// Under a titlebar the window's upper corners are square. Hyprland can only round all four, so such a texture is drawn
// in two strips. Its blur is finished by the time it gets here, and is not made twice.
using DrawTexture = void (*)(Render::GL::CGLElementRenderer *, Render::CRenderContext &, WP<CTexPassElement>, const CRegion &);
void onDrawTexture(Render::GL::CGLElementRenderer *renderer, Render::CRenderContext &ctx, WP<CTexPassElement> element, const CRegion &damage) {
    const auto original = reinterpret_cast<DrawTexture>(host->textures->m_original);
    const auto w = ctx.m_data.currentWindow.lock();
    const auto *bar = w && element && element->m_data.round > 0 && element->m_data.surface ? host->of(w.get()) : nullptr;
    if (!bar || !bar->shown()) return original(renderer, ctx, element, damage);
    auto &data = element->m_data;
    const CBox before = ctx.m_data.clipBox;
    const int round = data.round;
    const auto strip = [&](CBox clip, int rounding) {
        ctx.m_data.renderModif.applyToBox(clip);
        clip.round();
        if (!before.empty()) clip = clip.intersection(before);
        if (clip.empty()) return; // an empty clip box would mean none
        ctx.m_data.clipBox = clip;
        data.round = rounding;
        original(renderer, ctx, element, damage);
    };
    const double upper = std::min<double>(round + 2, data.box.h / 2);
    strip({data.box.x, data.box.y, data.box.w, upper}, 0);
    strip({data.box.x, data.box.y + upper, data.box.w, data.box.h - upper}, round);
    data.round = round;
    ctx.m_data.clipBox = before;
}

// ---- input -----------------------------------------------------------------------------------------------------------

void run(const PHLWINDOW &w, Button button) {
    switch (button) {
    case Button::minimize: announceMinimize(w); break;
    case Button::maximize:
        w->requestClientFullscreen({.fullscreen = {}, .maximized = !maximized(w), .fullscreenMonitor = {}, .origin = SClientFullscreenRequest::ORIGIN_FOREIGN_TOPLEVEL});
        break;
    case Button::close: w->sendClose(); break;
    case Button::none: break;
    }
}

void Titlebar::press(const Vector2D &local, bool touch) {
    const auto w = window.lock();
    if (g_pSeatManager->m_seatGrab) g_pSeatManager->setGrab(nullptr); // an open menu closes, as with a press anywhere else
    if (Desktop::focusState()->window() != w) Desktop::focusState()->fullWindowFocus(w, Desktop::FOCUS_REASON_CLICK);
    if (w->isFloating()) Desktop::windowState()->raise(w);
    const auto button = titlebar::buttonAt(local.x, local.y, box().w, host->look.left);
    if (button != Button::none) {
        state.pressed = state.hovered = button;
        m_lastPress = {};
        return damageEntire();
    }
    const auto now = std::chrono::steady_clock::now();
    const bool twice = now - m_lastPress < kDoubleClick && local.distance(m_lastPressAt) <= kDoubleClickApart;
    m_lastPress = twice ? std::chrono::steady_clock::time_point{} : now;
    m_lastPressAt = local;
    if (twice) return run(w, Button::maximize);
    if (!touch) dragFrom = local + box().pos();
}

void Titlebar::release(const Vector2D &local) {
    const auto pressed = state.pressed;
    letGo();
    if (pressed == Button::none || titlebar::buttonAt(local.x, local.y, box().w, host->look.left) != pressed) return;
    if (pressed != Button::close) state.hovered = Button::none; // the window goes away from under the cursor
    run(window.lock(), pressed);                                // last: it can take this titlebar with it
}

// The same drag an app starts from its own titlebar
void Titlebar::drag(const Vector2D &at) {
    if (!dragFrom || at.distance(*dragFrom) < kDragStart) return;
    const auto w = window.lock();
    const Vector2D from = *dragFrom;
    dragFrom.reset();
    m_lastPress = {};
    if (g_layoutManager->dragController()->target()) return;
    if (maximized(w) && w->isFloating()) { // comes off under the cursor, held at the same place of its bar
        const CBox wide = box();
        const double share = std::clamp((from.x - wide.x) / wide.w, 0.0, 1.0), down = from.y - wide.y;
        Fullscreen::controller()->setFullscreenMode(w, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
        CBox small = w->layoutTarget()->position();
        small.x = std::round(at.x - small.w * share);
        small.y = std::round(at.y - down + kHeight);
        g_layoutManager->setTargetGeom(small, w->layoutTarget());
    }
    g_layoutManager->beginDragTarget(w->layoutTarget(), MBIND_MOVE, std::nullopt, true);
}

bool Titlebar::onInputOnDeco(eInputType type, const Vector2D &at, std::any data) {
    if (!shown() || !host) return false;
    if (type == INPUT_TYPE_AXIS) return true;
    if (type != INPUT_TYPE_BUTTON) return false;
    const auto e = std::any_cast<IPointer::SButtonEvent>(data);
    const bool pressed = e.state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (pressed) host->taken.take(e.button);
    else if (!host->taken.forget(e.button)) return false; // pressed in the app, which waits for it
    if (e.button != kLeftButton) return true;
    const Vector2D local = at - box().pos();
    if (pressed) press(local, false);
    else release(local);
    return true;
}

PHLWINDOW Plugin::top(const Vector2D &at) const {
    return Desktop::viewState()->hitTest().windowAt(at, RESERVED_EXTENTS | INPUT_EXTENTS | ALLOW_FLOATING);
}

// Beside and above a titlebar Hyprland has no edge to resize by: it measures from the window below the bar
bool onEdge(const Titlebar &bar, const Vector2D &at) {
    static const auto resizes = CConfigValue<Config::INTEGER>("general:resize_on_border");
    static const auto extends = CConfigValue<Config::INTEGER>("general:extend_border_grab_area");
    const auto w = bar.window.lock();
    if (!*resizes || Fullscreen::controller()->isFullscreen(w)) return false;
    const CBox box = bar.box();
    return !box.containsPoint(at) && at.y < box.y + box.h && box.copy().expand(w->presentation().borderSize() + *extends).containsPoint(at);
}

bool covered(const Vector2D &at) { // a panel or the lock screen may be above everything
    if (g_pSessionLockManager->isSessionLocked()) return true;
    const auto m = State::monitorState()->query().vec(at).run();
    if (!m) return true;
    Vector2D local;
    PHLLS layer;
    const auto hit = Desktop::viewState()->hitTest();
    if (hit.layerPopupSurfaceAt(at, m, &local, &layer)) return true;
    for (const auto level : {ZWLR_LAYER_SHELL_V1_LAYER_TOP, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY})
        if (hit.layerSurfaceAt(at, &m->m_layerSurfaceLayers[level], &local, &layer)) return true;
    return false;
}

void Plugin::letGo() { // but for the one under a finger
    for (const auto &[w, bar] : bars)
        if (m_touch != bar) bar->letGo();
}

void Plugin::moved() {
    if (bars.empty()) return;
    // A release can get lost: to a panel, a bind, another plugin, the lock screen
    if (!g_pInputManager->hasHeldButtons() || g_pSessionLockManager->isSessionLocked()) letGo();
    for (const auto &[w, bar] : bars)
        if (bar->dragFrom && validMapped(bar->window) && bar->shown()) {
            const auto keep = bar; // whatever the drag sets off
            return keep->drag(g_pInputManager->getMouseCoordsInternal());
        }
    const auto at = g_pInputManager->getMouseCoordsInternal(); // the event has whole points only
    const Titlebar *over = nullptr;
    bool edge = false;
    if (!g_layoutManager->dragController()->target() && std::ranges::any_of(bars, [&](const auto &entry) {
            const auto &bar = *entry.second;
            return validMapped(bar.window) && bar.shown() && (bar.box().containsPoint(at) || onEdge(bar, at));
        })) {
        const auto w = top(at); // of several titlebars at the same place only this one's
        const auto *bar = w ? of(w.get()) : nullptr;
        if (bar && bar->shown() && !w->hasPopupAt(at) && !covered(at)) {
            if (bar->box().containsPoint(at)) over = bar;
            else edge = onEdge(*bar, at);
        }
    }
    for (const auto &[w, bar] : bars) {
        const CBox box = bar.get() == over ? bar->box() : CBox{};
        const auto button = bar.get() == over ? titlebar::buttonAt(at.x - box.x, at.y - box.y, box.w, look.left) : Button::none;
        // While one is held down, only that one answers
        bar->hover(bar->state.pressed != Button::none && button != bar->state.pressed ? Button::none : button);
    }
    edge = edge && !g_pInputManager->hasHeldButtons();
    if (edge == m_edge) return;
    m_edge = edge;
    // Before Hyprland looks at the edges it knows itself, so it has the last word
    if (edge) Pointer::Cursor::overrideController->setOverride("top_side", Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE);
    else Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE);
}

// Before the config's binds and the titlebars see it
void Plugin::clicked(const IPointer::SButtonEvent &e, Event::SCallbackInfo &info) {
    const bool pressed = e.state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (pressed) taken.forget(e.button); // a release that never came does not count for this one
    if (e.button != kLeftButton) return;
    if (pressed) letGo();
    const auto at = g_pInputManager->getMouseCoordsInternal();
    if (!pressed) {
        for (const auto &[w, bar] : bars) // let go somewhere else
            if (!bar->window.expired() && !bar->box().containsPoint(at)) bar->letGo();
            else bar->dragFrom.reset();
        return;
    }
    if (bars.empty() || g_layoutManager->dragController()->target() || g_pInputManager->getClickMode() != CLICKMODE_DEFAULT) return;
    const auto w = top(at);
    const auto *bar = w ? of(w.get()) : nullptr;
    if (!bar || !bar->shown() || !onEdge(*bar, at) || w->hasPopupAt(at) || covered(at)) return;
    // The app must not see this press. The release then finds nobody who holds the button, and only ends the drag.
    info.cancelled = true;
    if (g_pSeatManager->m_seatGrab) g_pSeatManager->setGrab(nullptr);
    g_layoutManager->beginDragTarget(w->layoutTarget(), MBIND_RESIZE, std::nullopt, true);
}

void Plugin::touched(const ITouch::SDownEvent &e, Event::SCallbackInfo &info) {
    if (const auto bar = m_touch.lock(); bar && e.touchID == m_finger) bar->letGo(), m_touch.reset(); // its end got lost
    if (bars.empty() || !e.device || !m_touch.expired()) return;
    auto m = State::monitorState()->query().name(e.device->m_boundOutput).run();
    if (!m) m = Desktop::focusState()->monitor();
    if (!m) return;
    const Vector2D at = m->m_position + e.pos * m->m_size;
    const auto w = top(at);
    const auto it = w ? bars.find(w.get()) : bars.end();
    if (it == bars.end() || !it->second->shown() || !it->second->box().containsPoint(at) || w->hasPopupAt(at) || covered(at)) return;
    info.cancelled = true;
    m_touch = it->second;
    m_touchOn = m;
    m_finger = e.touchID;
    m_touchAt = at - it->second->box().pos();
    const auto keep = it->second;
    keep->press(m_touchAt, true);
}

// ---- life ------------------------------------------------------------------------------------------------------------

CFunctionHook *hook(const std::string &name, const std::string &arguments, void *to) {
    for (const auto &found : HyprlandAPI::findFunctionsByName(plugin, name.substr(name.rfind(':') + 1))) {
        if (!found.demangled.starts_with(name + "(") || !found.demangled.contains(arguments)) continue;
        auto *made = HyprlandAPI::createFunctionHook(plugin, found.address, to);
        if (made && made->hook()) return made;
        if (made) HyprlandAPI::removeFunctionHook(plugin, made);
    }
    throw std::runtime_error("window-buttons: cannot hook " + name);
}

void Plugin::configure(const titlebar::Look &wanted) {
    if (wanted == look) return;
    const bool turned = wanted.left != look.left;
    look = wanted;
    for (const auto &[w, bar] : bars) {
        if (turned) bar->letGo(), bar->hover(Button::none); // the button is no longer under the cursor
        bar->damageEntire();
    }
}

Plugin::Plugin() {
    textures = hook("Render::GL::CGLElementRenderer::draw", "CTexPassElement", reinterpret_cast<void *>(&onDrawTexture));
    auto &on = Event::bus()->m_events;
    const auto listen = [this](auto &event, auto what) { m_listeners.push_back(event.listen(std::move(what))); };
    listen(on.window.create, [this](PHLWINDOW w) { watch(w); });
    listen(on.window.open, [this](PHLWINDOW w) {
        if (w) detach(w); // hidden and shown again, it still has the bar from before
        watch(w);
        consider(w, true);
    });
    listen(on.window.close, [this](PHLWINDOW w) {
        if (auto *bar = w ? of(w.get()) : nullptr) bar->letGo(), bar->gone = true;
    });
    listen(on.window.destroy, [this](PHLWINDOWREF w) { forget(w.get()); });
    listen(on.window.updateState, [this](PHLWINDOW w, const SWindowStateUpdate &) { consider(w); });
    listen(on.window.pin, [this](PHLWINDOW w) { consider(w); });
    listen(on.window.fullscreen, [this](PHLWINDOW w) {
        if (auto *bar = w ? of(w.get()) : nullptr) g_pDecorationPositioner->repositionDeco(bar);
        consider(w);
    });
    listen(on.window.active, [this](PHLWINDOW w, Desktop::eFocusReason) {
        consider(w);
        for (const auto &[of, bar] : bars)
            if (bar->state.focused != (of == w.get())) bar->damageEntire();
    });
    listen(on.window.title, [this](PHLWINDOW w) {
        if (auto *bar = w ? of(w.get()) : nullptr) bar->damageEntire();
    });
    listen(on.input.mouse.move, [this](Vector2D, Event::SCallbackInfo &) { moved(); });
    listen(on.input.mouse.button, [this](IPointer::SButtonEvent e, Event::SCallbackInfo &info) { clicked(e, info); });
    listen(on.input.touch.down, [this](ITouch::SDownEvent e, Event::SCallbackInfo &info) { touched(e, info); });
    listen(on.input.touch.motion, [this](ITouch::SMotionEvent e, Event::SCallbackInfo &info) {
        if (m_touch.expired() || e.touchID != m_finger) return;
        info.cancelled = true;
        const auto bar = m_touch.lock();
        if (const auto m = m_touchOn.lock(); m && !bar->window.expired()) m_touchAt = m->m_position + e.pos * m->m_size - bar->box().pos();
    });
    listen(on.input.touch.up, [this](ITouch::SUpEvent e, Event::SCallbackInfo &info) {
        if (m_touch.expired() || e.touchID != m_finger) return;
        info.cancelled = true;
        const auto bar = m_touch.lock();
        m_touch.reset();
        if (validMapped(bar->window)) {
            bar->release(m_touchAt);
            bar->hover(Button::none);
        }
    });
    listen(on.input.touch.cancel, [this](ITouch::SCancelEvent e, Event::SCallbackInfo &) {
        if (e.touchID != m_finger) return;
        if (const auto bar = m_touch.lock()) bar->letGo(), bar->hover(Button::none);
        m_touch.reset();
    });
}

Plugin::~Plugin() {
    m_listeners.clear();
    m_requests.clear();
    m_busy = true;
    if (m_edge) Pointer::Cursor::overrideController->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE);
    for (const auto &[w, bar] : std::unordered_map(bars)) // those of windows that are fading out, too
        if (const auto window = bar->window.lock()) remove(window);
    for (const auto &w : std::vector(Desktop::windowState()->windows()))
        if (validMapped(w)) tellCapabilities(w, false);
    bars.clear();
    HyprlandAPI::removeFunctionHook(plugin, textures);
}

// ---- Lua -------------------------------------------------------------------------------------------------------------
// Nothing here raises a Lua error: its longjmp would skip destructors, and a typo must not stop the rest of the config.

int luaConfigure(lua_State *lua) {
    if (!host || !lua_istable(lua, 1)) return lua_pushboolean(lua, false), 1;
    auto look = host->look;
    const auto text = [lua](const char *name) -> std::optional<std::string> {
        lua_pushstring(lua, name);
        lua_rawget(lua, 1);
        std::optional<std::string> value;
        if (lua_type(lua, -1) == LUA_TSTRING) value = lua_tostring(lua, -1);
        lua_pop(lua, 1);
        return value;
    };
    if (const auto color = titlebar::parseColor(text("background").value_or(""))) look.background = *color;
    if (const auto color = titlebar::parseColor(text("foreground").value_or(""))) look.foreground = *color;
    if (const auto font = text("font")) look.font = *font;
    if (const auto side = text("side")) look.left = *side == "left";
    host->configure(look);
    return lua_pushboolean(lua, true), 1;
}

int luaInset(lua_State *lua) {
    int inset = 0;
    if (host && lua_type(lua, 1) == LUA_TSTRING) {
        const auto *w = reinterpret_cast<const CWindow *>(std::strtoull(lua_tostring(lua, 1), nullptr, 16));
        const auto *bar = host->of(w); // only looked up, never followed
        if (bar && bar->shown()) inset = kHeight;
    }
    return lua_pushinteger(lua, inset), 1;
}

} // namespace

APICALL EXPORT std::string PLUGIN_API_VERSION() { return HYPRLAND_API_VERSION; }

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    plugin = handle;
    // Same source, same libraries, same options: everything above reads Hyprland's own objects
    if (std::string(__hyprland_api_get_hash()) != __hyprland_api_get_client_hash())
        throw std::runtime_error("window-buttons: built for another Hyprland, run `make clean install`");
    host = std::make_unique<Plugin>();
    for (const auto &w : std::vector(Desktop::windowState()->windows())) host->start(w);
    HyprlandAPI::addLuaFunction(plugin, "window_buttons", "configure", &luaConfigure);
    HyprlandAPI::addLuaFunction(plugin, "window_buttons", "inset", &luaInset);
    return {"window-buttons", "Minimize, maximize and close in every window", "os-shell", "1.0"};
}

APICALL EXPORT void PLUGIN_EXIT() { host.reset(); }
