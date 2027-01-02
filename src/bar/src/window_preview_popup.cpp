#include "window_preview_popup.hpp"

#include "UiUi/Views/ScrollView/ScrollEdgeEffect.h"

#include <malloc.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace os_shell::bar {
using namespace uiui;
using namespace std::chrono_literals;
using os_services::HyprWindow;

namespace {
constexpr double kCardPad = 4, kCardRadius = kPreviewRadius - kPreviewPad, kThumbRadius = kCardRadius - kCardPad;
static_assert(kCardRadius == 11 && kThumbRadius == 7);
constexpr double kHeader = 26, kIcon = 14, kClose = 20, kEmblem = 40;
constexpr double kThumbHeight = kPreviewCardHeight - kHeader - kCardPad;
constexpr double kRise = .2, kFall = .13, kFallForFocus = .08, kTravel = 6; // within the gap to the bar
// The glass goes a long way compared with the rest. ui::easeOut() would have a third of that behind it after one frame.
constexpr double kSlide = .3, kSlidePush = .3;
constexpr double kPageIn = .16, kPageOut = .11;
constexpr double kLight = .09, kUnlight = .16; // what is under the pointer, and no longer
constexpr auto kLeaving = 200ms;  // until nothing is left to be seen of a page or a card
constexpr auto kSettling = 260ms; // a click right after the cards have moved was meant for what was there before
constexpr auto kAsked = 1500ms;   // for a window to close: one that asks the user first is a card like the others again
constexpr auto kFresh = 1s;
constexpr auto kPeekWait = 220ms, kPeekNext = 65ms, kPeekLeave = 80ms; // Aero Peek settle, card-to-card slide, gap grace
constexpr size_t kCapturesAtOnce = 3, kCapturesAhead = 6, kCapturesKept = 32, kPagesLeaving = 2;
constexpr int kCaptureTries = 2;
constexpr int kEnterLooks = 60;

ipr::Transform3D towards(BarEdge edge, double way) {
    auto moved = ipr::Transform3D::identity;
    const bool rail = edge == BarEdge::Left || edge == BarEdge::Right;
    (rail ? moved.m41 : moved.m42) = edge == BarEdge::Bottom || edge == BarEdge::Right ? way : -way;
    return moved;
}

// ui::place() compares with where a view is drawn right now. One that has only just been sent off still is where it
// came from, so sending it back there would be taken for done. What is animated here is therefore always set.
void put(View &view, const RectD &frame) { view.setFrame(ui::rect(frame)); }

void fade(View &view, double alpha, double seconds) {
    View::animate(seconds, 0, AnimationOptions(AnimationCurve::EaseOut), [&] { view.setAlpha(alpha); });
}

void slide(bool animated, const std::function<void()> &changes) {
    if (animated) View::animateSpring(kSlide, 0, kSlidePush * 2 * std::numbers::pi / kSlide, 0, {}, changes);
    else View::performWithoutAnimation(changes);
}

wayland::LayerConfig surfaceConfig(BarEdge edge, const std::string &output, const PreviewLayout &layout, SizeD screen) {
    using namespace wayland;
    const bool rail = edge == BarEdge::Left || edge == BarEdge::Right;
    const auto whole = [](double value) { return int32_t(std::lround(value)); };
    const auto &at = layout.surface;
    LayerConfig config;
    config.nameSpace = "os-bar-preview";
    config.output = output;
    config.layer = Layer::Top;
    config.exclusiveZone = -1;
    config.keyboard = KeyboardInteractivity::None;
    config.size = rail ? Size{whole(at.width), 0} : Size{0, whole(at.height)};
    config.anchors = rail ? AnchorTop | AnchorBottom : AnchorLeft | AnchorRight;
    switch (edge) {
        case BarEdge::Bottom: config.anchors |= AnchorBottom; config.margins.bottom = whole(screen.height - at.bottom()); break;
        case BarEdge::Top: config.anchors |= AnchorTop; config.margins.top = whole(at.y); break;
        case BarEdge::Left: config.anchors |= AnchorLeft; config.margins.left = whole(at.x); break;
        case BarEdge::Right: config.anchors |= AnchorRight; config.margins.right = whole(screen.width - at.right()); break;
    }
    return config;
}
} // namespace

struct WindowPreviewPopup::Card {
    explicit Card(const HyprWindow &window) : address(window.address), stableId(window.stableId) {
        box = std::make_shared<View>();

        tile = ui::ActionButton::create();
        box->addSubview(tile);

        // Resting subtle fill for the active window when not hovered
        activePlate = ui::plate(kCardRadius, ui::color::hover());
        activePlate->setAlpha(0);
        tile->add(activePlate);

        icon = ui::IconView::create();
        tile->add(icon);

        title = ui::label("", 12, FontWeight::Medium, ui::color::ink(), TextAlignment::Left);
        tile->add(title);

        badge = ui::label("", 10.5, FontWeight::Medium, ui::color::faint(), TextAlignment::Right);
        tile->add(badge);

        // What stands in for the picture until it arrives, or for good if there is none
        standIn = std::make_shared<View>();
        standIn->setUserInteractionEnabled(false);
        tile->add(standIn);
        standIn->addSubview(placeholder = ui::plate(kThumbRadius, ui::color::hover()));
        emblem = std::make_shared<ImageView>();
        emblem->setContentGravity(ipr::ContentGravity::ResizeAspect);
        emblem->setUserInteractionEnabled(false);
        standIn->addSubview(emblem);
        letter = ui::label("", 20, FontWeight::Semibold, ui::color::ink());
        standIn->addSubview(letter);

        shade = ui::plate(kThumbRadius, Color::clear());
        ui::lift(*shade);
        shade->layer()->setShadowPathIsBounds(true);
        shade->setAlpha(0);
        tile->add(shade);

        picture = std::make_shared<ImageView>();
        picture->setContentGravity(ipr::ContentGravity::Resize);
        picture->setClipsToBounds(true);
        ui::setRadius(*picture, kThumbRadius);
        picture->setUserInteractionEnabled(false);
        picture->setAlpha(0);
        tile->add(picture);

        // Above `tile` as a sibling, so clicking it never triggers focus. Not hidden at rest but clear, which takes no
        // pointer either: that way it can also fade out.
        closeBtn = ui::ActionButton::create();
        closeBtn->seat({0, 0, kClose, kClose}, kClose / 2);
        closeGlyph = ui::IconView::create("xmark", 9.5, ImageSymbolWeight::Bold);
        closeGlyph->setFrame({0, 0, kClose, kClose});
        closeBtn->add(closeGlyph);
        closeBtn->setAlpha(0);
        box->addSubview(closeBtn);
    }

    void update(const ShellContext &context, const HyprWindow &window, bool active, bool several, int focusedWorkspace, bool animated) {
        if (!pictured && window.width > 0 && window.height > 0) {
            const double next = std::clamp(double(window.height) / window.width, .35, 1.8);
            if (std::exchange(ratio, next) != next && rect.width > 0) View::performWithoutAnimation([this] { layoutThumb(); });
        }
        const std::string name = !window.title.empty() ? window.title
                                 : !window.appClass.empty() ? window.appClass
                                 : "제목 없는 창";
        ui::setText(*title, name);
        const auto font = Font::systemFont(12, active ? FontWeight::Semibold : FontWeight::Medium);
        if (!(title->font() == font)) title->setFont(font);

        // Only what the thumbnail does not tell: parked, or on another workspace
        std::string tag;
        if (window.parked()) tag = "보관됨";
        else if (window.workspaceId > 0 && window.workspaceId != focusedWorkspace) tag = workspaceBadge(window);
        if (badge->text() != tag) {
            badge->setText(tag);
            if (rect.width > 0) View::performWithoutAnimation([this] { layoutHeader(); });
        }

        if (std::exchange(appClass, window.appClass) != window.appClass || !named) {
            named = true;
            const auto smallIcon = ui::appPicture(context, appClass, kIcon);
            const auto bigIcon = ui::appPicture(context, appClass, kEmblem);
            icon->setImage(smallIcon);
            hasIcon = bool(smallIcon);
            emblem->setImage(bigIcon ? bigIcon : smallIcon);
            ui::setText(*letter, (bigIcon || smallIcon) ? "" : monogram(appClass.empty() ? name : appClass));
        }
        if (const bool plate = active && several; std::exchange(plated, plate) != plate) showPlate(animated);
    }

    // A first picture fades in over what stood in for it, a newer one takes its place
    void setImage(std::shared_ptr<const Image> image, bool animated) {
        if (!image || image == picture->image()) return;
        const double next = std::clamp(image->size().height / std::max(1., image->size().width), .35, 1.8);
        // Rounding alone must not move the picture out of the place that was kept for it
        const bool reshaped = std::abs(next - ratio) > .015;
        if (reshaped) ratio = next;
        picture->setImage(std::move(image));
        if (reshaped && rect.width > 0) View::performWithoutAnimation([this] { layoutThumb(); });
        if (std::exchange(pictured, true)) return;
        const auto show = [this] {
            picture->setAlpha(1);
            shade->setAlpha(1);
            standIn->setAlpha(0);
        };
        if (animated) View::animate(.16, 0, AnimationOptions(AnimationCurve::EaseOut), show);
        else View::performWithoutAnimation(show);
    }

    void layout(const RectD &frame) { // also within an animation
        put(*box, frame);
        if (rect.width != frame.width || rect.height != frame.height) {
            rect = frame;
            const double w = frame.width, h = frame.height;
            put(*tile, {0, 0, w, h});
            tile->seat({0, 0, w, h}, kCardRadius);
            put(*activePlate, {0, 0, w, h});
            put(*closeBtn, {w - kClose - 3, (kHeader - kClose) / 2, kClose, kClose});
            layoutHeader();
            layoutThumb();
        }
        rect = frame;
    }

    // The close button has its room also while it is not there, so that the title stays as it is under the pointer
    void layoutHeader() {
        const double w = rect.width, iconX = kCardPad + 2;
        icon->setHidden(!hasIcon);
        put(*icon, {iconX, (kHeader - kIcon) / 2, kIcon, kIcon});
        const double textX = hasIcon ? iconX + kIcon + 5 : iconX;
        const double badgeW = badge->text().empty() ? 0 : std::min(52., ui::textWidth(*badge));
        put(*badge, {w - badgeW - kCardPad - 2, 0, std::max(1., badgeW), kHeader});
        put(*title, {textX, 0, std::max(1., w - textX - std::max(kClose + 6, badgeW > 0 ? badgeW + 10 : 0)), kHeader});
    }

    void layoutThumb() {
        const double areaW = std::max(1., rect.width - 2 * kCardPad), areaH = kThumbHeight;
        const double wide = ui::snap(std::clamp(areaH / ratio, 1., areaW)), tall = ui::snap(std::min(areaH, wide * ratio));
        const RectD shown{ui::snap(kCardPad + (areaW - wide) / 2), ui::snap(kHeader + (areaH - tall) / 2), wide, tall};
        put(*picture, shown);
        put(*shade, shown);
        put(*standIn, shown);
        put(*placeholder, {0, 0, wide, tall});
        put(*emblem, {ui::snap((wide - kEmblem) / 2), ui::snap((tall - kEmblem) / 2), kEmblem, kEmblem});
        put(*letter, {0, ui::snap((tall - 26) / 2), wide, 26});
    }

    void setCardHover(bool inside) {
        if (std::exchange(hovered, inside) != inside) light();
    }

    void setCloseHover(bool inside) {
        if (std::exchange(closeHovered, inside) == inside) return;
        closeBtn->choose(inside, inside ? kLight : kUnlight);
        light();
    }

    // Going from the card to its close button tells of leaving the one before or after entering the other
    void light() {
        const bool next = hovered || closeHovered;
        if (std::exchange(lit, next) == next) return;
        tile->choose(lit, lit ? kLight : kUnlight);
        showPlate(true);
        fade(*closeBtn, lit ? 1 : 0, lit ? kLight : kUnlight);
        fade(*badge, lit ? 0 : 1, lit ? kLight : kUnlight);
    }

    void unlight() {
        hovered = false;
        setCloseHover(false);
        light();
    }

    void showPlate(bool animated) {
        const double alpha = plated && !lit ? 1 : 0;
        if (animated) fade(*activePlate, alpha, lit ? kLight : kUnlight);
        else View::performWithoutAnimation([&] { activePlate->setAlpha(alpha); });
    }

    std::string address, stableId, appClass;
    double ratio = .625;
    RectD rect;
    bool pictured = false, named = false, hasIcon = false, plated = false;
    bool hovered = false, closeHovered = false, lit = false;
    std::optional<Clock::time_point> asked; // to close

    std::shared_ptr<View> box;
    std::shared_ptr<ui::ActionButton> tile, closeBtn;
    std::shared_ptr<View> activePlate, standIn, placeholder, shade;
    std::shared_ptr<ui::IconView> icon, closeGlyph;
    std::shared_ptr<ImageView> emblem, picture;
    std::shared_ptr<Label> title, badge, letter;
};

// The cards of one app. In the middle of the glass whatever size that has, so both move as one.
struct WindowPreviewPopup::Page {
    explicit Page(std::string key) : appKey(std::move(key)) {
        box = std::make_shared<View>();
        scroll = std::make_shared<ScrollView>();
        scroll->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
        scroll->setBounces(false);
        scroll->setDelaysContentTouches(false);
        scroll->setShowsHorizontalScrollIndicator(false);
        scroll->setShowsVerticalScrollIndicator(false);
        scroll->topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
        box->addSubview(scroll);
    }

    void center(SizeD glass) const { put(*box, {(glass.width - size.width) / 2, (glass.height - size.height) / 2, size.width, size.height}); }

    std::string appKey;
    SizeD size;
    std::shared_ptr<View> box;
    std::shared_ptr<ScrollView> scroll;
    std::vector<std::shared_ptr<Card>> cards;
};

WindowPreviewPopup::WindowPreviewPopup(ShellContext &context)
    : context_(context), later_(context.app.loop()),
      hideTimer_(context.app.loop(), [this] { finishHide(); }),
      enterTimer_(context.app.loop(), [this] { enterWhenSeen(); }),
      afterTimer_(context.app.loop(), [this] {
          if (const auto after = std::exchange(after_, nullptr)) after();
      }),
      leaveTimer_(context.app.loop(), [this] { dropLeaving(); }),
      askedTimer_(context.app.loop(), [this] { forgetAsked(); }),
      peekTimer_(context.app.loop(), [this] { applyPeek(); }) {}

WindowPreviewPopup::~WindowPreviewPopup() {
    closeNow();
}

void WindowPreviewPopup::setAppearance(UserInterfaceStyle style) {
    appearance_ = style;
    if (host_) host_->setAppearance(style);
}

RectD WindowPreviewPopup::frame() const {
    const auto &at = layout_.surface, &glass = layout_.glass;
    return {at.x + glass.x, at.y + glass.y, glass.width, glass.height};
}

// ---- Opening ----

void WindowPreviewPopup::ensureHost(const wayland::LayerConfig &config) {
    if (!root_) {
        root_ = ui::RootView::create();
        root_->onPointerInside = [this](bool inside) {
            if (std::exchange(pointerInside_, inside) == inside) return;
            if (!inside) {
                stopPeek(false);
                if (left_) {
                    left_.reset();
                    updateInput();
                }
            }
            if (const auto tell = request_.onPointerInside) tell(inside); // a copy: it may bring another request
        };
        root_->onPointerMove = [this](PointD at) {
            const auto &now = layout_.input;
            if (!left_ || at.x < now.x || at.x >= now.right() || at.y < now.y || at.y >= now.bottom()) return;
            left_.reset();
            updateInput();
        };
        holder_ = std::make_shared<View>();
        glass_ = ui::glass(kPreviewRadius);
        content_ = std::make_shared<View>();
        ui::setRadius(*content_, kPreviewRadius);
        content_->setClipsToBounds(true);
        root_->addSubview(holder_);
        holder_->addSubview(glass_);
        ui::lay(*glass_, content_);
    }
    if (!host_) {
        host_ = LinuxHost::createPanel(context_.app, config, context_.makeBackend(), [root = root_] { return ui::controllerFor(root); });
        ui::enableHover(*host_);
        host_->setAppearance(appearance_.value_or(context_.uiStyle()));
        host_->setAdaptiveAppearance(true);
        host_->setClosedHandler([this] {
            later_.run([this, life = life_] {
                if (life == life_) closeNow();
            });
        });
    } else if (host_->surface().layerConfig() != config) {
        host_->surface().setLayerConfig(config);
    }
}

void WindowPreviewPopup::show(Request request) {
    afterTimer_.stop();
    if (const auto after = std::exchange(after_, nullptr)) after(); // the last choice still counts
    const auto *hypr = context_.services.hypr;
    const auto info = ui::outputInfo(context_.app, request.output);
    std::vector<const HyprWindow *> windows;
    if (hypr && ui::isKnown(info)) {
        for (const auto &address : request.windows) {
            if (const auto *window = hypr->window(address)) windows.push_back(window);
        }
    }
    if (windows.empty()) return close(); // which the last one's owner hears of

    const bool wasVisible = isVisible(), wasOpen = open_;
    const bool turns = !wasVisible || request_.appKey != request.appKey;
    if (turns) stopPeek(false);
    else if ((peeking_ || !pendingPeek_.empty()) && !pendingPeek_.empty() &&
             std::ranges::find(windows, pendingPeek_, &HyprWindow::address) == windows.end()) {
        stopPeek(false);
    }
    hideTimer_.stop();
    request_ = std::move(request);
    open_ = true;
    looking_ = false;
    scale_ = std::max(1., info.scale);
    const SizeD screen = ui::sizeOf(info);
    const RectD input = left_.value_or(layout_.input);
    const bool shrinks = wasOpen && !turns && pointerInside_;
    layout_ = previewLayout(request_.edge, request_.anchor, windows.size(), screen);
    layout_.glass.x = ui::snap(layout_.glass.x); // the compositor does that for a surface, not for what lies in one
    layout_.glass.y = ui::snap(layout_.glass.y);

    // Asked for first: making the surface takes longer than taking the pictures, which then are there from the start
    wantCaptures(windows, turns);
    pumpCaptures();

    const auto config = surfaceConfig(request_.edge, request_.output, layout_, screen);
    const bool stays = wasVisible && host_->surface().layerConfig() == config; // or it starts anew from another place
    ensureHost(config);
    const bool mapped = stays && host_->surface().isMapped();
    const bool animated = mapped && !pendingEnter_;
    turnTo(request_.appKey, animated);
    fill(windows, animated);
    arrange(animated);
    const auto &now = layout_.input;
    const bool less = now.width < input.width - .5 || now.height < input.height - .5;
    left_ = shrinks && less ? std::optional(input) : std::nullopt;
    updateInput();

    if (!stays) {
        View::performWithoutAnimation([this] {
            holder_->setAlpha(.02);
            holder_->setTransform(towards(request_.edge, kTravel));
        });
    }
    if (!mapped) {
        if (!pendingEnter_) {
            framesBefore_ = host_->surface().stats().presents;
            enterLooks_ = 0;
            pendingEnter_ = true;
        }
        host_->show();
        enterWhenSeen();
    } else if (!wasOpen && !pendingEnter_) {
        enter(); // from where it was on its way out
    }
}

// The way in starts with the first frame on the screen, see ui::Overlay::enterWhenSeen()
void WindowPreviewPopup::enterWhenSeen() {
    if (!open_ || !host_ || !pendingEnter_) return;
    if ((!host_->surface().isMapped() || host_->surface().stats().presents == framesBefore_) && enterLooks_++ < kEnterLooks) {
        enterTimer_.start(4ms);
        return;
    }
    enter();
}

void WindowPreviewPopup::enter() {
    enterTimer_.stop();
    pendingEnter_ = false;
    ui::easeOut(kRise, [this] {
        holder_->setAlpha(1);
        holder_->setTransform(ipr::Transform3D::identity);
    });
}

// ---- Content ----

void WindowPreviewPopup::turnTo(const std::string &appKey, bool animated) {
    if (page_ && page_->appKey == appKey) return;
    if (page_) {
        page_->box->setUserInteractionEnabled(false);
        for (const auto &card : page_->cards) card->unlight();
        if (animated) {
            fade(*page_->box, 0, kPageOut);
            leaving_.push_back(std::move(page_));
            leaveTimer_.start(kLeaving);
        } else {
            page_->box->removeFromSuperview();
        }
        page_.reset();
    }
    const auto back = std::ranges::find(leaving_, appKey, &Page::appKey);
    if (back != leaving_.end()) { // it has not even left
        page_ = std::move(*back);
        leaving_.erase(back);
        page_->box->setUserInteractionEnabled(true);
    } else {
        page_ = std::make_shared<Page>(appKey);
        View::performWithoutAnimation([&] { page_->box->setAlpha(animated ? 0 : 1); });
        content_->addSubview(page_->box);
    }
    if (animated) fade(*page_->box, 1, kPageIn);
    while (leaving_.size() > kPagesLeaving) {
        leaving_.front()->box->removeFromSuperview();
        leaving_.erase(leaving_.begin());
    }
}

void WindowPreviewPopup::fill(const std::vector<const HyprWindow *> &windows, bool animated) {
    const auto *hypr = context_.services.hypr;
    const auto *active = hypr->activeWindow();
    const bool fresh = page_->size.width <= 0;
    auto before = std::exchange(page_->cards, {});
    for (const auto *window : windows) {
        // Hyprland gives the address of a closed window to a new one before long
        const auto found = std::ranges::find_if(before, [&](const auto &card) {
            return card && card->address == window->address && card->stableId == window->stableId;
        });
        const bool isNew = found == before.end();
        auto card = isNew ? makeCard(*window) : std::move(*found);
        card->update(context_, *window, window == active, windows.size() > 1, hypr->focusedWorkspace(), animated && !isNew);
        if (const auto it = captures_.find(card->stableId); it != captures_.end()) card->setImage(it->second.image, animated && !isNew);
        if (isNew) {
            const RectD at = previewCard(layout_, request_.edge, page_->cards.size());
            View::performWithoutAnimation([&] {
                card->layout(at);
                if (animated && !fresh) card->box->setAlpha(0);
            });
            page_->scroll->addSubview(card->box);
            if (animated && !fresh) fade(*card->box, 1, kPageIn);
        }
        page_->cards.push_back(std::move(card));
    }
    for (const auto &card : before) {
        if (!card) continue;
        shrankAt_ = Clock::now();
        card->box->setUserInteractionEnabled(false);
        if (animated) {
            fade(*card->box, 0, kPageOut);
            gone_.push_back(card->box);
            leaveTimer_.start(kLeaving);
        } else {
            card->box->removeFromSuperview();
        }
    }
}

// Glass, pages and cards on one curve: what is in the middle of the glass stays there all the way
void WindowPreviewPopup::arrange(bool animated) {
    const SizeD size{layout_.glass.width, layout_.glass.height};
    if (page_->size.width <= 0) {
        page_->size = size;
        View::performWithoutAnimation([&] {
            const auto now = content_->bounds().size; // it starts in the glass as that is right now
            page_->center(animated ? SizeD{now.width, now.height} : size);
            put(*page_->scroll, {0, 0, size.width, size.height});
        });
    }
    page_->size = size;
    page_->scroll->setContentSize({layout_.content.width, layout_.content.height});
    page_->scroll->setScrollEnabled(layout_.scrolls);
    page_->scroll->topEdgeEffect().setHidden(!layout_.scrolls);
    if (!animated) {
        View::performWithoutAnimation([this] { // it may have a transform, which a frame cannot be set with
            const auto &at = layout_.surface;
            holder_->setBounds({0, 0, at.width, at.height});
            holder_->setCenter({at.width / 2, at.height / 2});
        });
    }
    slide(animated, [&] {
        put(*glass_, layout_.glass);
        put(*content_, {0, 0, size.width, size.height});
        for (const auto &page : leaving_) page->center(size);
        page_->center(size);
        put(*page_->scroll, {0, 0, size.width, size.height});
        for (size_t i = 0; i < page_->cards.size(); ++i) page_->cards[i]->layout(previewCard(layout_, request_.edge, i));
    });
}

void WindowPreviewPopup::dropLeaving() {
    leaveTimer_.stop();
    for (const auto &page : std::exchange(leaving_, {})) page->box->removeFromSuperview();
    for (const auto &box : std::exchange(gone_, {})) box->removeFromSuperview();
}

std::shared_ptr<WindowPreviewPopup::Card> WindowPreviewPopup::makeCard(const HyprWindow &window) {
    auto card = std::make_shared<Card>(window);
    const std::weak_ptr<Card> weak = card;
    card->tile->onHover = [this, weak](bool inside) {
        if (const auto it = weak.lock()) {
            const bool wasLit = it->lit;
            it->setCardHover(inside);
            if (it->lit != wasLit) cardHoverChanged(it, it->lit);
        }
    };
    card->closeBtn->onHover = [this, weak](bool inside) {
        if (const auto it = weak.lock()) {
            const bool wasLit = it->lit;
            it->setCloseHover(inside);
            if (it->lit != wasLit) cardHoverChanged(it, it->lit);
        }
    };
    card->tile->setAction([this, weak](const auto &) {
        later_.run([this, weak] {
            const auto it = weak.lock();
            if (!it || !open_) return;
            const auto button = it->tile->mouseButton;
            if (button == ui::Button::Middle) return askToClose(it);
            if (button != ui::Button::Left || it->asked || Clock::now() < shrankAt_ + kSettling) return;
            stopPeek(true);
            close([focus = request_.onFocus, address = it->address] {
                if (focus) focus(address);
            });
        });
    });
    card->closeBtn->setAction([this, weak](const auto &) {
        later_.run([this, weak] {
            if (const auto it = weak.lock(); it && open_ && it->closeBtn->mouseButton != ui::Button::Right) askToClose(it);
        });
    });
    return card;
}

// Once for each window, and not for the one that has just come under a pointer that clicks twice
void WindowPreviewPopup::askToClose(const std::shared_ptr<Card> &card) {
    const auto now = Clock::now();
    if (card->asked || now < shrankAt_ + kSettling || std::ranges::find(page_->cards, card) == page_->cards.end()) return;
    stopPeek(false);
    card->asked = now;
    fade(*card->box, .45, kPageOut);
    if (!askedTimer_.isActive()) askedTimer_.start(kAsked);
    if (const auto ask = request_.onCloseWindow) ask(card->address);
}

void WindowPreviewPopup::forgetAsked() {
    if (!page_) return;
    std::optional<Clock::time_point> next;
    const auto now = Clock::now();
    for (const auto &card : page_->cards) {
        if (!card->asked) continue;
        if (now >= *card->asked + kAsked - 5ms) {
            card->asked.reset();
            fade(*card->box, 1, kPageIn);
        } else if (!next || *card->asked < *next) {
            next = card->asked;
        }
    }
    if (next) askedTimer_.start(std::max<Clock::duration>(*next + kAsked - now, 1ms));
}

void WindowPreviewPopup::cardHoverChanged(const std::shared_ptr<Card> &card, bool inside) {
    if (!open_) return;
    if (inside) {
        if (card->asked) return;
        pendingPeek_ = card->address;
        peekTimer_.start(peeking_ ? kPeekNext : kPeekWait);
    } else if (pendingPeek_ == card->address) {
        pendingPeek_.clear();
        if (peeking_) peekTimer_.start(kPeekLeave);
        else peekTimer_.stop();
    }
}

void WindowPreviewPopup::applyPeek() {
    if (!open_ || pendingPeek_.empty()) return stopPeek(false);
    peeking_ = true;
    if (const auto peek = request_.onPeek) peek(pendingPeek_);
}

void WindowPreviewPopup::stopPeek(bool commit) {
    peekTimer_.stop();
    pendingPeek_.clear();
    if (!std::exchange(peeking_, false)) return;
    if (const auto end = request_.onEndPeek) end(commit);
}

void WindowPreviewPopup::updateInput() {
    if (!host_) return;
    std::vector<wayland::Rect> region;
    // The glass may shrink away from under a pointer that is on its way to the next card. Only if that goes elsewhere it leaves.
    const auto input = left_.value_or(layout_.input);
    // On its way out it lets clicks through. Not with the pointer on it, which would then be over the window behind, and
    // with it the focus.
    if (open_ || pointerInside_) region.push_back({input.x, input.y, input.width, input.height});
    host_->surface().setInputRegion(std::move(region));
}

// ---- Pictures ----

// `again` for an app the pointer came back to: what is known of it shows at once, and is replaced if it is old
void WindowPreviewPopup::wantCaptures(const std::vector<const HyprWindow *> &windows, bool again) {
    const auto &all = context_.services.hypr->windows();
    const auto now = Clock::now();
    std::erase_if(captures_, [&](const auto &entry) { return std::ranges::find(all, entry.first, &HyprWindow::stableId) == all.end(); });
    wanted_.clear();
    for (const auto *window : windows) {
        if (!window->stableId.empty()) wanted_.push_back(window->stableId);
    }
    if (again) {
        queue_.clear();
        failures_.clear();
    }
    for (const auto &id : wanted_) {
        const auto known = captures_.find(id);
        if (known != captures_.end() && !(again && now > known->second.taken + kFresh)) continue;
        if (!inFlight_.contains(id) && failures_[id] < kCaptureTries && std::ranges::find(queue_, id) == queue_.end()) queue_.push_back(id);
    }
    while (captures_.size() > kCapturesKept) {
        auto oldest = captures_.end();
        for (auto it = captures_.begin(); it != captures_.end(); ++it) {
            if (std::ranges::find(wanted_, it->first) != wanted_.end()) continue;
            if (oldest == captures_.end() || it->second.taken < oldest->second.taken) oldest = it;
        }
        if (oldest == captures_.end()) break;
        captures_.erase(oldest);
    }
}

void WindowPreviewPopup::lookAhead(const std::vector<std::string> &windows, const std::string &output) {
    if (!context_.services.hypr) return;
    if (!open_) {
        looking_ = true;
        scale_ = std::max(1., ui::outputInfo(context_.app, output).scale);
    }
    for (const auto &address : windows) {
        const auto *window = context_.services.hypr->window(address);
        if (!window || window->stableId.empty() || inFlight_.size() >= kCapturesAhead) continue;
        if (!captures_.contains(window->stableId) && !inFlight_.contains(window->stableId)) capture(window->stableId);
    }
}

void WindowPreviewPopup::forget() {
    if (!std::exchange(looking_, false)) return;
    ++life_;
    inFlight_.clear();
    if (!hideTimer_.isActive()) captures_.clear();
}

void WindowPreviewPopup::capture(const std::string &stableId) {
    auto *screencopy = context_.services.screencopy;
    if (!screencopy) return;
    const auto pixels = [this](double points) { return int(std::ceil(points * scale_)); };
    inFlight_.insert(stableId);
    screencopy->capture(os_services::CaptureTarget::ofWindow(stableId),
                        later_.guard([this, life = life_, stableId](const os_services::ImagePtr &image, const std::string &) { captured(life, stableId, image); }),
                        pixels(kPreviewCardWidth - 2 * kCardPad), pixels(kThumbHeight));
}

void WindowPreviewPopup::pumpCaptures() {
    if (!open_) return;
    // One of another app may take long to fail, and must not hold these up
    const auto busy = [this] { return size_t(std::ranges::count_if(wanted_, [this](const auto &id) { return inFlight_.contains(id); })); };
    while (!queue_.empty() && busy() < kCapturesAtOnce) {
        const auto id = std::move(queue_.front());
        queue_.erase(queue_.begin());
        if (std::ranges::find(wanted_, id) != wanted_.end()) capture(id);
    }
}

void WindowPreviewPopup::captured(uint64_t life, const std::string &stableId, const os_services::ImagePtr &pixels) {
    if (life != life_) return;
    inFlight_.erase(stableId);
    if (const auto image = ui::toImage(pixels, scale_)) {
        captures_[stableId] = {image, Clock::now()};
        if (page_) {
            const auto it = std::ranges::find(page_->cards, stableId, &Card::stableId);
            if (it != page_->cards.end()) (*it)->setImage(image, !pendingEnter_);
        }
    } else if (std::ranges::find(wanted_, stableId) != wanted_.end() && ++failures_[stableId] < kCaptureTries) {
        queue_.push_back(stableId);
    }
    pumpCaptures();
}

// ---- Closing ----

void WindowPreviewPopup::close(std::function<void()> after) {
    if (!open_) {
        stopPeek(bool(after));
        forget();
        if (after) after();
        return;
    }
    open_ = false;
    stopPeek(bool(after));
    ++life_;
    enterTimer_.stop();
    askedTimer_.stop();
    queue_.clear();
    inFlight_.clear();
    after_ = std::move(after);
    if (!host_) return finishHide();
    const double seconds = after_ ? kFallForFocus : kFall;
    ui::easeOut(seconds, [this] {
        holder_->setAlpha(0);
        holder_->setTransform(towards(request_.edge, kTravel));
    });
    updateInput();
    // Also where no frame has been seen yet: the next app under the pointer may take the surface over as it is
    hideTimer_.start(std::chrono::milliseconds(int(seconds * 1000) + 20));
}

void WindowPreviewPopup::closeNow() {
    open_ = looking_ = false;
    stopPeek(false);
    ++life_;
    after_ = nullptr;
    afterTimer_.stop();
    finishHide();
}

void WindowPreviewPopup::finishHide() {
    if (open_) return;
    stopPeek(false);
    hideTimer_.stop();
    enterTimer_.stop();
    pendingEnter_ = false;
    const auto tell = std::exchange(pointerInside_, false) ? request_.onPointerInside : nullptr;
    clearContent();
    retireHost();
    if (tell) tell(false);
    notifyClosed();
    if (after_) afterTimer_.start(20ms); // Hyprland first gives the focus to what is under the pointer
}

void WindowPreviewPopup::clearContent() {
    dropLeaving();
    askedTimer_.stop();
    if (page_) page_->box->removeFromSuperview();
    page_.reset();
    if (!looking_) {
        captures_.clear();
        inFlight_.clear();
    }
    wanted_.clear();
    queue_.clear();
    failures_.clear();
    left_.reset();
    shrankAt_ = {};
}

// Off the screen at once, but destroyed only after the current event, which the host may still be handing out
void WindowPreviewPopup::retireHost() {
    if (!host_) return;
    host_->setClosedHandler({});
    host_->hide();
    retiredFrames_ += host_->surface().stats().presents;
    const auto controller = host_->contentWindow()->rootViewController();
    host_->contentWindow()->setRootViewController(nullptr);
    if (controller) controller->setView(nullptr);
    root_.reset();
    holder_.reset();
    glass_.reset();
    content_.reset();
    retired_.push_back(std::move(host_));
    later_.run([this] {
        retired_.clear();
        ::malloc_trim(0);
    });
}

void WindowPreviewPopup::notifyClosed() {
    request_.appKey.clear();
    request_.windows.clear();
    if (const auto closed = std::exchange(request_.onClosed, {})) closed();
}

} // namespace os_shell::bar
