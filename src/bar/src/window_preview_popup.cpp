#include "window_preview_popup.hpp"

#include "UiUi/Views/ScrollView/ScrollEdgeEffect.h"

#include <malloc.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace os_shell::bar {
using namespace uiui;
using os_services::HyprMonitor;
using os_services::HyprWindow;

namespace {
// Outer glass and concentric inner cards: R_outer(16) - kPad(5) = kCardRadius(11), R_card(11) - kCardPad(4) = kThumbRadius(7).
constexpr double kRadius = 16, kPad = 5, kCardRadius = kRadius - kPad, kThumbRadius = kCardRadius - 4;
constexpr double kCardWidth = 204, kMinCardWidth = 152, kCardHeight = 146, kCardGap = 4;
constexpr double kHeader = 26, kCardPad = 4, kIcon = 14, kClose = 20;
constexpr double kRise = .14, kFall = .11, kTravel = 5;
constexpr size_t kCapturesAtOnce = 3;
constexpr int kCaptureTries = 2;
constexpr int kEnterLooks = 60;

ipr::Transform3D towards(BarEdge edge, double way) {
    auto moved = ipr::Transform3D::identity;
    const bool rail = edge == BarEdge::Left || edge == BarEdge::Right;
    (rail ? moved.m41 : moved.m42) = edge == BarEdge::Bottom || edge == BarEdge::Right ? way : -way;
    return moved;
}

const HyprMonitor *monitorFor(const std::vector<HyprMonitor> &monitors, int id) {
    const auto it = std::ranges::find(monitors, id, &HyprMonitor::id);
    return it == monitors.end() ? nullptr : &*it;
}
} // namespace

struct WindowPreviewPopup::Card {
    explicit Card(std::string addr) : address(std::move(addr)) {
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

        // Fallback plate + emblem while the window capture arrives (or for parked/offscreen windows)
        placeholder = ui::plate(kThumbRadius, ui::color::hover());
        tile->add(placeholder);

        emblem = std::make_shared<ImageView>();
        emblem->setContentGravity(ipr::ContentGravity::ResizeAspect);
        emblem->setUserInteractionEnabled(false);
        tile->add(emblem);

        letter = ui::label("", 20, FontWeight::Semibold, ui::color::ink());
        tile->add(letter);

        shade = ui::plate(kThumbRadius, Color::clear());
        ui::lift(*shade);
        shade->layer()->setShadowPathIsBounds(true);
        shade->setHidden(true);
        tile->add(shade);

        picture = std::make_shared<ImageView>();
        picture->setContentGravity(ipr::ContentGravity::Resize);
        picture->setClipsToBounds(true);
        ui::setRadius(*picture, kThumbRadius);
        picture->setUserInteractionEnabled(false);
        picture->setAlpha(0);
        tile->add(picture);

        // Close button sits above `tile` as a sibling so clicking it never triggers focus.
        closeBtn = ui::ActionButton::create();
        closeBtn->seat({0, 0, kClose, kClose}, kClose / 2);
        closeGlyph = ui::IconView::create("xmark", 9.5, ImageSymbolWeight::Bold);
        closeGlyph->setFrame({0, 0, kClose, kClose});
        closeBtn->add(closeGlyph);
        closeBtn->setAlpha(0);
        closeBtn->setHidden(true);
        box->addSubview(closeBtn);
    }

    void updateWindow(const ShellContext &context, const HyprWindow &window, const HyprMonitor *monitor, bool isActive,
                      bool multiWindow, int focusedWorkspace) {
        stableId = window.stableId;
        active = isActive;
        if (!pictured && window.width > 0 && window.height > 0) {
            ratio = std::clamp(double(window.height) / window.width, .35, 1.8);
        }
        const std::string name = !window.title.empty() ? window.title
                                 : !window.appClass.empty() ? window.appClass
                                 : "제목 없는 창";
        ui::setText(*title, name);
        const auto font = Font::systemFont(12, isActive ? FontWeight::Semibold : FontWeight::Medium);
        if (!(title->font() == font)) title->setFont(font);

        // Show badge only when useful (parked, or on another workspace)
        std::string tag;
        if (window.parked()) tag = "보관됨";
        else if (window.workspaceId > 0 && window.workspaceId != focusedWorkspace) tag = workspaceBadge(window);
        else if (const auto st = stateBadge(window, monitor); st == "최대화" || st == "전체 화면") tag = "";
        ui::setText(*badge, tag);

        if (std::exchange(appClass, window.appClass) != window.appClass || !named) {
            named = true;
            const auto smallIcon = ui::appPicture(context, appClass, kIcon);
            const auto bigIcon = ui::appPicture(context, appClass, 40);
            icon->setImage(smallIcon);
            hasIcon = bool(smallIcon);
            emblem->setImage(bigIcon ? bigIcon : smallIcon);
            ui::setText(*letter, (bigIcon || smallIcon) ? "" : monogram(appClass.empty() ? name : appClass));
        }

        showActivePlate = isActive && multiWindow;
        refreshHighlight(false);
    }

    void setImage(std::shared_ptr<const Image> image, bool animate) {
        if (!image || image == picture->image()) return;
        pictured = true;
        ratio = std::clamp(image->size().height / std::max(1., image->size().width), .35, 1.8);
        picture->setImage(std::move(image));
        layoutThumb();
        if (animate) {
            View::animate(.12, 0, AnimationOptions(AnimationCurve::EaseOut), [this] {
                picture->setAlpha(1);
                placeholder->setAlpha(0);
                emblem->setAlpha(0);
                letter->setAlpha(0);
            });
        } else {
            View::performWithoutAnimation([this] {
                picture->setAlpha(1);
                placeholder->setAlpha(0);
                emblem->setAlpha(0);
                letter->setAlpha(0);
            });
        }
    }

    void layout(RectD frame) {
        rect = frame;
        const double w = frame.width, h = frame.height;
        ui::place(*box, frame);
        ui::place(*tile, {0, 0, w, h});
        tile->seat({0, 0, w, h}, kCardRadius);
        ui::place(*activePlate, {0, 0, w, h});
        ui::place(*closeBtn, {w - kClose - 3, (kHeader - kClose) / 2, kClose, kClose});
        layoutHeader();
        layoutThumb();
    }

    void layoutHeader() {
        const double w = rect.width;
        const double iconX = kCardPad + 2;
        icon->setHidden(!hasIcon);
        ui::place(*icon, {iconX, (kHeader - kIcon) / 2, kIcon, kIcon});
        const double textX = hasIcon ? iconX + kIcon + 5 : kCardPad + 2;
        const bool showClose = hovered || closeHovered;
        const double badgeW = (!showClose && !badge->text().empty()) ? std::min(52., ui::textWidth(*badge)) : 0;
        const double rightRoom = showClose ? (kClose + 6) : (badgeW > 0 ? badgeW + 10 : kCardPad + 2);
        badge->setHidden(badgeW <= 0);
        if (badgeW > 0) ui::place(*badge, {w - badgeW - kCardPad - 2, 0, badgeW, kHeader});
        ui::place(*title, {textX, 0, std::max(1., w - textX - rightRoom), kHeader});
    }

    void layoutThumb() {
        const double w = rect.width, h = rect.height;
        const double areaX = kCardPad, areaY = kHeader;
        const double areaW = std::max(1., w - 2 * kCardPad);
        const double areaH = std::max(1., h - kHeader - kCardPad);
        ui::place(*placeholder, {areaX, areaY, areaW, areaH});
        const bool hasEmblem = bool(emblem->image());
        emblem->setHidden(pictured || !hasEmblem);
        letter->setHidden(pictured || hasEmblem);
        ui::place(*emblem, {ui::snap(areaX + (areaW - 40) / 2), ui::snap(areaY + (areaH - 40) / 2), 40, 40});
        ui::place(*letter, {areaX, ui::snap(areaY + (areaH - 26) / 2), areaW, 26});

        // Aspect-preserved thumbnail centered inside the thumb area
        const double wide = ui::snap(std::clamp(areaH / ratio, 1., areaW));
        const double tall = ui::snap(std::min(areaH, wide * ratio));
        const RectD shown{ui::snap(areaX + (areaW - wide) / 2), ui::snap(areaY + (areaH - tall) / 2), wide, tall};
        ui::place(*picture, shown);
        ui::place(*shade, shown);
        shade->setHidden(!pictured);
    }

    void setCardHover(bool inside) {
        if (std::exchange(hovered, inside) == inside) return;
        refreshHighlight(true);
    }

    void setCloseHover(bool inside) {
        if (std::exchange(closeHovered, inside) == inside) return;
        closeBtn->choose(inside, .08);
        refreshHighlight(true);
    }

    void refreshHighlight(bool animated) {
        const bool lit = hovered || closeHovered;
        tile->choose(lit, animated ? (lit ? .08 : .11) : 0);
        const double plateAlpha = (!lit && showActivePlate) ? 1. : 0.;
        if (animated) {
            View::animate(.10, 0, AnimationOptions(AnimationCurve::EaseOut), [this, plateAlpha] {
                activePlate->setAlpha(plateAlpha);
            });
        } else {
            View::performWithoutAnimation([this, plateAlpha] { activePlate->setAlpha(plateAlpha); });
        }
        if (lit) {
            if (closeBtn->isHidden()) {
                View::performWithoutAnimation([this] {
                    closeBtn->setAlpha(0);
                    closeBtn->setHidden(false);
                });
            }
            if (animated) {
                View::animate(.09, 0, AnimationOptions(AnimationCurve::EaseOut), [this] { closeBtn->setAlpha(1); });
            } else {
                View::performWithoutAnimation([this] { closeBtn->setAlpha(1); });
            }
        } else if (!closeBtn->isHidden()) {
            View::performWithoutAnimation([this] {
                closeBtn->setAlpha(0);
                closeBtn->setHidden(true);
            });
        }
        layoutHeader();
    }

    std::string address, stableId, appClass;
    double ratio = .625;
    RectD rect;
    bool pictured = false, named = false, hasIcon = false;
    bool active = false, showActivePlate = false;
    bool hovered = false, closeHovered = false;

    std::shared_ptr<View> box;
    std::shared_ptr<ui::ActionButton> tile, closeBtn;
    std::shared_ptr<View> activePlate, placeholder, shade;
    std::shared_ptr<ui::IconView> icon, closeGlyph;
    std::shared_ptr<ImageView> emblem, picture;
    std::shared_ptr<Label> title, badge, letter;
};

WindowPreviewPopup::WindowPreviewPopup(ShellContext &context)
    : context_(context), later_(context.app.loop()),
      hideTimer_(context.app.loop(), [this] { finishHide(); }),
      enterTimer_(context.app.loop(), [this] { enterWhenSeen(); }),
      afterTimer_(context.app.loop(), [this] {
          if (const auto after = std::exchange(after_, nullptr)) after();
      }) {}

WindowPreviewPopup::~WindowPreviewPopup() {
    closeNow();
}

void WindowPreviewPopup::setAppearance(UserInterfaceStyle style) {
    appearance_ = style;
    if (host_) host_->setAppearance(style);
}

void WindowPreviewPopup::ensureHost(const wayland::LayerConfig &config) {
    if (!root_) {
        root_ = ui::RootView::create();
        root_->onPointerInside = [this](bool inside) {
            if (std::exchange(pointerInside_, inside) != inside && request_.onPointerInside) {
                request_.onPointerInside(inside);
            }
        };
        holder_ = std::make_shared<View>();
        card_ = ui::glass(kRadius);
        root_->addSubview(holder_);
        holder_->addSubview(card_);
    }
    if (!host_) {
        const auto rootView = root_;
        host_ = LinuxHost::createPanel(context_.app, config, context_.makeBackend(), [rootView] {
            return ui::controllerFor(rootView);
        });
        ui::enableHover(*host_);
        host_->setAppearance(appearance_.value_or(context_.uiStyle()));
        host_->setAdaptiveAppearance(true);
        host_->setClosedHandler([this, session = session_] {
            later_.run([this, session] {
                if (session == session_) closeNow();
            });
        });
    } else if (host_->surface().layerConfig() != config) {
        host_->surface().setLayerConfig(config);
    }
}

void WindowPreviewPopup::show(Request request) {
    const bool wasOpen = open_ && host_ != nullptr;
    const bool sameApp = wasOpen && request_.appKey == request.appKey;
    afterTimer_.stop();
    if (const auto after = std::exchange(after_, nullptr)) after();
    hideTimer_.stop();
    enterTimer_.stop();
    pendingEnter_ = false;
    request_ = std::move(request);
    open_ = true;
    if (!sameApp) ++session_;

    if (request_.windows.empty() || !context_.services.hypr) {
        closeNow();
        return;
    }

    const bool animateIn = !wasOpen;
    if (!sameApp) {
        queue_.clear();
        inFlight_.clear();
        failures_.clear();
    }
    rebuild(animateIn);
    if (!open_) return;

    if (animateIn) {
        framesBefore_ = host_->surface().stats().presents;
        enterLooks_ = 0;
        pendingEnter_ = true;
        host_->show();
        enterWhenSeen();
    } else if (!host_->isShown()) {
        host_->show();
    }
    pumpCaptures();
}

void WindowPreviewPopup::refresh() {
    if (!open_ || !context_.services.hypr) return;
    // Prune closed windows from request_.windows while keeping order
    const auto &all = context_.services.hypr->windows();
    std::erase_if(request_.windows, [&](const std::string &addr) {
        return std::ranges::find(all, addr, &HyprWindow::address) == all.end();
    });
    if (request_.windows.empty()) {
        close();
        return;
    }
    // Keep only captures of still-open windows
    std::erase_if(captures_, [&](const auto &entry) {
        return std::ranges::find(all, entry.first, &HyprWindow::stableId) == all.end();
    });
    rebuild(false);
    if (open_) pumpCaptures();
}

void WindowPreviewPopup::enterWhenSeen() {
    if (!open_ || !host_ || !pendingEnter_) return;
    if ((!host_->surface().isMapped() || host_->surface().stats().presents == framesBefore_) && enterLooks_++ < kEnterLooks) {
        enterTimer_.start(std::chrono::milliseconds(4));
        return;
    }
    pendingEnter_ = false;
    if (!host_->surface().isMapped()) return;
    ui::easeOut(kRise, [this] {
        if (holder_) holder_->setAlpha(1);
        if (content_) content_->setTransform(ipr::Transform3D::identity);
    });
}

void WindowPreviewPopup::rebuild(bool animateIn) {
    const auto *hypr = context_.services.hypr;
    if (!hypr) {
        closeNow();
        return;
    }
    const auto info = ui::outputInfo(context_.app, request_.output);
    if (!ui::isKnown(info)) {
        closeNow();
        return;
    }
    scale_ = std::max(1., info.scale);
    const SizeD outputSize = ui::sizeOf(info);
    const bool rail = request_.edge == BarEdge::Left || request_.edge == BarEdge::Right;

    // Collect live windows in requested order
    std::vector<const HyprWindow *> list;
    list.reserve(request_.windows.size());
    for (const auto &addr : request_.windows) {
        if (const auto *w = hypr->window(addr)) list.push_back(w);
    }
    if (list.empty()) {
        close();
        return;
    }

    const size_t n = list.size();
    double width = 0, height = 0, contentWidth = 0, contentHeight = 0;
    if (rail) {
        cardWidth_ = kCardWidth;
        width = cardWidth_ + 2 * kPad;
        contentWidth = width;
        contentHeight = 2 * kPad + double(n) * kCardHeight + double(n - 1) * kCardGap;
        height = std::min(contentHeight, std::max(kCardHeight + 2 * kPad, outputSize.height - 2 * kEndMargin));
    } else {
        const double maxW = std::max(kMinCardWidth + 2 * kPad, outputSize.width - 2 * kEndMargin);
        const double idealW = 2 * kPad + double(n) * kCardWidth + double(n - 1) * kCardGap;
        if (idealW <= maxW) {
            cardWidth_ = kCardWidth;
            width = idealW;
            contentWidth = idealW;
        } else {
            const double shrunk = std::floor((maxW - 2 * kPad - double(n - 1) * kCardGap) / double(n));
            cardWidth_ = std::clamp(shrunk, kMinCardWidth, kCardWidth);
            contentWidth = 2 * kPad + double(n) * cardWidth_ + double(n - 1) * kCardGap;
            width = std::min(contentWidth, maxW);
        }
        height = kCardHeight + 2 * kPad;
        contentHeight = height;
    }
    width = std::ceil(width);
    height = std::ceil(height);
    surfaceSize_ = {width, height};

    const PointD origin = popupOrigin(request_.edge, request_.anchor, {width, height}, outputSize);
    wayland::LayerConfig config;
    config.nameSpace = "os-bar-preview";
    config.output = request_.output;
    config.layer = wayland::Layer::Top;
    config.anchors = wayland::AnchorTop | wayland::AnchorLeft;
    config.size = {int32_t(width), int32_t(height)};
    config.exclusiveZone = -1;
    config.margins = {int32_t(std::lround(origin.y)), 0, 0, int32_t(std::lround(origin.x))};
    config.keyboard = wayland::KeyboardInteractivity::None;

    ensureHost(config);

    // Keep existing cards for unchanged addresses so thumbnails never flash on refresh
    std::vector<std::shared_ptr<Card>> oldCards = std::move(cards_);
    cards_.clear();
    const auto *activeWin = hypr->activeWindow();
    const std::string activeAddr = activeWin ? activeWin->address : "";
    const int focusedWs = hypr->focusedWorkspace();
    const auto &monitors = hypr->monitors();

    for (const auto *win : list) {
        std::shared_ptr<Card> card;
        if (const auto it = std::ranges::find(oldCards, win->address, &Card::address); it != oldCards.end()) {
            card = std::move(*it);
            oldCards.erase(it);
        } else {
            card = std::make_shared<Card>(win->address);
            const std::weak_ptr<Card> weakCard = card;
            const std::string addr = win->address;
            card->tile->onHover = [this, weakCard](bool inside) {
                if (!open_) return;
                if (const auto c = weakCard.lock()) c->setCardHover(inside);
            };
            card->tile->setAction([this, addr, weakCard](const auto &) {
                const auto c = weakCard.lock();
                const auto btn = c ? c->tile->mouseButton : ui::Button::Left;
                later_.run([this, addr, btn, weakCard] {
                    if (!open_ || weakCard.expired()) return;
                    if (btn == ui::Button::Middle) {
                        if (request_.onCloseWindow) request_.onCloseWindow(addr);
                    } else if (btn == ui::Button::Left) {
                        auto focus = request_.onFocus;
                        close([focus = std::move(focus), addr] {
                            if (focus) focus(addr);
                        });
                    }
                });
            });
            card->closeBtn->onHover = [this, weakCard](bool inside) {
                if (!open_) return;
                if (const auto c = weakCard.lock()) c->setCloseHover(inside);
            };
            card->closeBtn->setAction([this, addr, weakCard](const auto &) {
                later_.run([this, addr, weakCard] {
                    if (!open_ || weakCard.expired()) return;
                    if (request_.onCloseWindow) request_.onCloseWindow(addr);
                });
            });
        }
        card->updateWindow(context_, *win, monitorFor(monitors, win->monitor), win->address == activeAddr, n > 1, focusedWs);
        cards_.push_back(std::move(card));
    }

    View::performWithoutAnimation([&] {
        root_->setFrame({0, 0, width, height});
        holder_->setFrame({0, 0, width, height});
        card_->setFrame({0, 0, width, height});
        if (!content_) {
            content_ = std::make_shared<View>();
            ui::lay(*card_, content_);
        }
        content_->setFrame({0, 0, width, height});
        const bool scrollable = (contentWidth > width + .5) || (contentHeight > height + .5);
        if (scrollable) {
            ui::setRadius(*content_, kRadius);
            content_->setClipsToBounds(true);
        } else {
            content_->setClipsToBounds(false);
        }
        if (!scroll_) {
            scroll_ = std::make_shared<ScrollView>();
            scroll_->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
            scroll_->setBounces(false);
            scroll_->setDelaysContentTouches(false);
            scroll_->setShowsHorizontalScrollIndicator(false);
            scroll_->setShowsVerticalScrollIndicator(false);
            scroll_->topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
            content_->addSubview(scroll_);
        }
        for (const auto &gone : oldCards) {
            if (gone && gone->box) gone->box->removeFromSuperview();
        }
        scroll_->setFrame({0, 0, width, height});
        scroll_->setContentSize({contentWidth, contentHeight});
        scroll_->setScrollEnabled(scrollable);
        scroll_->topEdgeEffect().setHidden(!scrollable);
        for (const auto &card : cards_) {
            if (card->box->superview() != scroll_) scroll_->addSubview(card->box);
        }
        layoutCards();
        if (animateIn) {
            holder_->setAlpha(.02);
            content_->setTransform(towards(request_.edge, kTravel));
        } else {
            holder_->setAlpha(1);
            content_->setTransform(ipr::Transform3D::identity);
        }
    });

    for (auto &card : cards_) {
        snapshot(*card);
    }
}

void WindowPreviewPopup::layoutCards() {
    const bool rail = request_.edge == BarEdge::Left || request_.edge == BarEdge::Right;
    double cursor = kPad;
    for (const auto &card : cards_) {
        const RectD box = rail ? RectD{kPad, cursor, cardWidth_, kCardHeight}
                               : RectD{cursor, kPad, cardWidth_, kCardHeight};
        card->layout(box);
        cursor += (rail ? kCardHeight : cardWidth_) + kCardGap;
    }
}

void WindowPreviewPopup::snapshot(Card &card) {
    const auto &id = card.stableId;
    if (!context_.services.screencopy || id.empty()) return;
    if (const auto it = captures_.find(id); it != captures_.end()) {
        card.setImage(it->second, false);
    } else if (!inFlight_.contains(id) && failures_[id] < kCaptureTries && std::ranges::find(queue_, id) == queue_.end()) {
        queue_.push_back(id);
    }
}

void WindowPreviewPopup::pumpCaptures() {
    if (!open_ || !context_.services.screencopy) return;
    const int maxW = int(std::ceil((cardWidth_ - 2 * kCardPad) * scale_));
    const int maxH = int(std::ceil((kCardHeight - kHeader - kCardPad) * scale_));
    const uint64_t session = session_;
    while (open_ && inFlight_.size() < kCapturesAtOnce && !queue_.empty()) {
        const auto id = std::move(queue_.front());
        queue_.erase(queue_.begin());
        if (std::ranges::find(cards_, id, &Card::stableId) == cards_.end()) continue;
        inFlight_.insert(id);
        context_.services.screencopy->capture(
            os_services::CaptureTarget::ofWindow(id),
            later_.guard([this, session, id](const os_services::ImagePtr &pixels, const std::string &) {
                captured(session, id, pixels);
            }),
            maxW, maxH
        );
    }
}

void WindowPreviewPopup::captured(uint64_t session, const std::string &stableId, const os_services::ImagePtr &pixels) {
    inFlight_.erase(stableId);
    if (!open_ || session != session_) return;
    if (auto image = ui::toImage(pixels, scale_)) {
        if (const auto it = std::ranges::find(cards_, stableId, &Card::stableId); it != cards_.end()) {
            (*it)->setImage(image, true);
        }
        captures_[stableId] = std::move(image);
    } else {
        ++failures_[stableId];
    }
    pumpCaptures();
}

void WindowPreviewPopup::close(std::function<void()> after) {
    if (!open_) {
        if (after) after();
        return;
    }
    open_ = false;
    ++session_;
    pendingEnter_ = false;
    enterTimer_.stop();
    queue_.clear();
    inFlight_.clear();
    after_ = std::move(after);
    if (host_ && host_->isShown() && host_->surface().isMapped()) {
        const double dur = after_ ? .08 : kFall;
        ui::easeOut(dur, [this] {
            if (holder_) holder_->setAlpha(0);
        });
        hideTimer_.start(std::chrono::milliseconds(int(dur * 1000) + 20));
    } else {
        finishHide();
    }
}

void WindowPreviewPopup::closeNow() {
    open_ = false;
    ++session_;
    pendingEnter_ = false;
    after_ = nullptr;
    enterTimer_.stop();
    hideTimer_.stop();
    afterTimer_.stop();
    queue_.clear();
    inFlight_.clear();
    finishHide();
}

void WindowPreviewPopup::finishHide() {
    if (open_) return;
    hideTimer_.stop();
    enterTimer_.stop();
    const bool wasInside = std::exchange(pointerInside_, false);
    clearContent();
    retireHost();
    if (wasInside && request_.onPointerInside) {
        auto cb = request_.onPointerInside;
        cb(false);
    }
    notifyClosed();
    if (after_) {
        afterTimer_.start(std::chrono::milliseconds(20));
    }
}

void WindowPreviewPopup::clearContent() {
    cards_.clear();
    captures_.clear();
    queue_.clear();
    inFlight_.clear();
    failures_.clear();
    if (scroll_) {
        scroll_->removeFromSuperview();
        scroll_.reset();
    }
    if (content_) {
        content_->removeFromSuperview();
        content_.reset();
    }
}

void WindowPreviewPopup::retireHost() {
    if (!host_) return;
    retiredFrames_ += host_->surface().stats().presents;
    host_->setClosedHandler({});
    host_->hide();
    if (const auto window = host_->contentWindow()) {
        const auto controller = window->rootViewController();
        window->setRootViewController(nullptr);
        if (controller) controller->setView(nullptr);
    }
    if (root_) {
        root_->removeFromSuperview();
        root_.reset();
    }
    holder_.reset();
    card_.reset();
    retired_.push_back(std::move(host_));
    later_.run([this] {
        retired_.clear();
        ::malloc_trim(0);
    });
}

void WindowPreviewPopup::notifyClosed() {
    request_.appKey.clear();
    request_.windows.clear();
    if (auto closed = std::exchange(request_.onClosed, {})) closed();
}

} // namespace os_shell::bar
