#include "os_shell/core/edge_bubbles_panel.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace os_shell::core {
namespace {

using namespace std::chrono_literals;
using uiui::Color;
using uiui::View;
using uiui::wayland::GlassProfile;
using uiui::wayland::Rect;

// The tip: one line of the window's title, 12 away from the circle it names.
constexpr int kTipMax = 320, kTipHeight = 36, kTipPadding = 16;
constexpr int kTipGap = 12 - (EdgeBubblesPanel::kWidth - EdgeBubblesPanel::kBubble) / 2;
constexpr int kTipWidth = kTipMax + kTipGap;
constexpr double kIconSize = 24;
constexpr auto kTipRest = 360ms, kTipBridge = 85ms;

std::shared_ptr<uiui::ViewController> controllerFor(const std::shared_ptr<View> &view) {
    auto controller = std::make_shared<uiui::ViewController>();
    controller->setView(view);
    return controller;
}

std::string initial(std::string_view name) {
    if (const auto dot = name.rfind('.'); dot != name.npos && dot + 1 < name.size()) name.remove_prefix(dot + 1);
    if (name.empty()) return "?";
    size_t count = 1;
    while (count < name.size() && (name[count] & 0xc0) == 0x80) ++count;
    std::string result(name.substr(0, count));
    if (result[0] >= 'a' && result[0] <= 'z') result[0] -= 'a' - 'A';
    return result;
}

} // namespace

EdgeBubblesPanel::EdgeBubblesPanel(ShellContext &context)
    : context_(context), tipDelay_(context.app.loop(), [this] {
          if (hoveredSlot_ >= 0) showTooltip();
          else hideTooltip();
      }), deferred_(context.app.loop()) {
    auto config = uiui::wayland::panels::bubbles({kWidth, kHeight});
    host_ = uiui::LinuxHost::createPanel(context.app, config, context.makeBackend(), [this] {
        root_ = std::make_shared<View>();
        bubbles_.resize(kSlots);
        for (size_t i = 0; i < bubbles_.size(); ++i) {
            auto &bubble = bubbles_[i];
            bubble.glass = makeCompositorGlassCard(kBubble / 2, uiui::GlassEffectStyle::Clear);
            bubble.glass->setHidden(true);
            root_->addSubview(bubble.glass);
            const auto &content = bubble.glass->contentView();

            bubble.button = PressableView::create(kBubble / 2);
            bubble.button->setFrame({0, 0, kBubble, kBubble});
            bubble.button->setFill({.hovered = ink(ShellPalette::surfaceHover),
                                    .pressed = ink(ShellPalette::inkPrimary).withAlphaComponent(.09f)});
            bubble.button->onPrimary = [this, i] { press(i, false); };
            bubble.button->onSecondary = [this, i] { press(i, true); };
            bubble.button->onHover = [this, i](bool inside) { hover(i, inside); };
            content->addSubview(bubble.button);

            bubble.icon = std::make_shared<uiui::ImageView>();
            bubble.icon->setContentGravity(ipr::ContentGravity::ResizeAspect);
            bubble.icon->setFrame({(kBubble - kIconSize) / 2, (kBubble - kIconSize) / 2, kIconSize, kIconSize});
            bubble.button->addSubview(bubble.icon);
            bubble.letter = makeLabel(16, uiui::FontWeight::Semibold, ShellPalette::inkPrimary, uiui::TextAlignment::Center);
            bubble.letter->setFrame({2, 12, kBubble - 4, 24});
            bubble.button->addSubview(bubble.letter);
        }
        return controllerFor(root_);
    });
    enableHover(*host_);
    for (const auto &bubble : bubbles_) applyPanelProfile(*host_, bubble.glass, GlassProfile::Clear);

    // One click-through surface for the whole stack. The capsule follows the pointer
    // within it, so switching apps never unmaps and recreates the tooltip.
    config.nameSpace = "os-bubbles-tooltip";
    config.size.width = kTipWidth;
    config.margins.right = kWidth;
    tipHost_ = uiui::LinuxHost::createPanel(context.app, config, context.makeBackend(), [this] {
        auto root = std::make_shared<View>();
        tipCard_ = makeCompositorGlassCard(kTipHeight / 2, uiui::GlassEffectStyle::Clear);
        root->addSubview(tipCard_);
        tipTitle_ = makeLabel(14, uiui::FontWeight::Medium, ShellPalette::inkPrimary);
        tipCard_->contentView()->addSubview(tipTitle_);
        return controllerFor(root);
    });
    tipHost_->surface().setInputRegion(std::vector<Rect>{});
    applyPanelProfile(*tipHost_, tipCard_, GlassProfile::Clear);
    setAppearance(context.isLight());

    if (auto *hypr = context.services.hypr) {
        changedId_ = hypr->changed.connect([this] { sync(); });
        eventId_ = hypr->event.connect([this](const auto &name, const auto &) {
            if (name == "closewindow") sync();
        });
    }
    if (auto *system = context.services.system) prefsId_ = system->prefsChanged.connect([this] { layout(); });
    if (auto *apps = context.services.apps) {
        iconsId_ = apps->iconThemeChanged.connect([this] {
            for (auto &bubble : bubbles_) bubble.icon_.clear();
            layout();
        });
    }
    sync();
}

EdgeBubblesPanel::~EdgeBubblesPanel() { shutdown(); }

bool EdgeBubblesPanel::onLeft() const {
    const auto *system = context_.services.system;
    return system && system->barPrefs().edge == "right";
}

std::vector<std::string> EdgeBubblesPanel::slots() const {
    std::vector<std::string> result;
    if (isVisible()) {
        for (const auto &bubble : bubbles_) {
            if (!bubble.address.empty()) result.push_back(bubble.address);
        }
    }
    return result;
}

void EdgeBubblesPanel::sync() {
    if (!host_) return;
    const auto *hypr = context_.services.hypr;
    std::vector<Item> parked;
    if (hypr) {
        for (const auto *window : hypr->bubbleWindows()) {
            parked.push_back({window->address, window->appClass.empty() ? window->initialClass : window->appClass,
                              window->title});
        }
    }
    const auto *monitor = focusedMonitor(hypr);
    if (items_ == parked && isVisible() == (enabled_ && !parked.empty()) &&
        (!monitor || host_->surface().layerConfig().output == monitor->name)) return;
    items_ = std::move(parked);
    layout();
}

void EdgeBubblesPanel::layout() {
    if (!host_) return;
    if (!enabled_ || items_.empty()) {
        page_ = 0;
        hideTooltip();
        host_->hide();
        return;
    }

    const bool left = onLeft();
    const auto *monitor = focusedMonitor(context_.services.hypr);
    for (const auto *surface : {host_.get(), tipHost_.get()}) {
        auto config = surface->surface().layerConfig();
        const int inset = surface == host_.get() ? 0 : kWidth;
        config.output = monitor ? monitor->name : "";
        config.anchors = left ? uiui::wayland::AnchorLeft : uiui::wayland::AnchorRight;
        config.margins = {0, left ? 0 : inset, 0, left ? inset : 0};
        if (config != surface->surface().layerConfig()) {
            hideTooltip();
            surface->surface().setLayerConfig(config);
        }
    }

    const bool paging = items_.size() > kSlots;
    const size_t perPage = paging ? kSlots - 1 : kSlots;
    if (page_ * perPage >= items_.size()) page_ = 0;
    const size_t first = page_ * perPage;
    const size_t shown = std::min(perPage, items_.size() - first);
    const size_t count = shown + size_t(paging);
    const double top = (kHeight - double(count) * (kBubble + kGap) + kGap) / 2;
    std::vector<Rect> input;
    for (size_t i = 0; i < bubbles_.size(); ++i) {
        auto &bubble = bubbles_[i];
        const auto address = i < shown ? items_[first + i].address :
                             i < count ? "+" + std::to_string(items_.size() - shown) : "";
        if (bubble.address != address) {
            if (hoveredSlot_ == int(i)) hideTooltip();
            if (bubble.button->isHovered()) bubble.button->onHover(false);
            bubble.button->resetInteraction();
            bubble.address = address;
        }
        bubble.glass->setHidden(i >= count);
        if (i >= count) continue;
        const double x = (kWidth - kBubble) / 2, y = top + i * (kBubble + kGap);
        bubble.glass->setFrame({x, y, kBubble, kBubble});
        input.push_back({x, y, kBubble, kBubble});
        if (i < shown) {
            showIcon(bubble, items_[first + i]);
        } else {
            bubble.icon_.clear();
            bubble.icon->setHidden(true);
            bubble.letter->setHidden(false);
            bubble.letter->setText(address);
        }
    }
    host_->surface().setInputRegion(std::move(input));
    host_->show();
    if (hoveredSlot_ >= 0 && tipHost_->isShown()) showTooltip();
}

void EdgeBubblesPanel::showIcon(Bubble &bubble, const Item &item) {
    const std::string key = item.appClass.empty() ? item.title : item.appClass;
    if (!bubble.icon_.empty() && bubble.icon_ == key) return;
    bubble.icon_ = key;
    os_services::ImagePtr image;
    if (auto *apps = context_.services.apps; apps && !item.appClass.empty()) {
        const auto *app = apps->forWindowClass(item.appClass);
        if (app) image = apps->icon(*app, int(kIconSize * 2));
        if (!image) image = apps->icons().load(item.appClass, int(kIconSize * 2));
    }
    bubble.icon->setImage(rgbaImageToUiUi(image, 2));
    const bool fallback = !bubble.icon->image();
    bubble.icon->setHidden(fallback);
    bubble.letter->setHidden(!fallback);
    if (fallback) bubble.letter->setText(initial(key));
}

void EdgeBubblesPanel::press(size_t slot, bool secondary) {
    const auto address = bubbles_[slot].address;
    if (address.empty()) return;
    deferred_.post([this, address, secondary] {
        if (!isVisible()) return;
        hideTooltip();
        if (address.front() == '+') {
            ++page_;
            layout();
            return;
        }
        auto *hypr = context_.services.hypr;
        const auto *window = hypr ? hypr->window(address) : nullptr;
        if (!window || !window->parked()) return;
        if (secondary) hypr->closeWindow(address);
        else hypr->unparkBubble(address, true);
    });
}

void EdgeBubblesPanel::hover(size_t slot, bool hovered) {
    if (!hovered) {
        if (hoveredSlot_ == int(slot)) {
            hoveredSlot_ = -1;
            // Bridge the gaps: from one circle to the next the tip is there at once
            if (tipHost_->isShown()) tipDelay_.start(kTipBridge);
            else tipDelay_.stop();
        }
        return;
    }
    if (!isVisible()) return;
    tipDelay_.stop();
    hoveredSlot_ = int(slot);
    if (tipHost_->isShown()) showTooltip();
    else tipDelay_.start(kTipRest);
}

void EdgeBubblesPanel::showTooltip() {
    if (hoveredSlot_ < 0) return;
    const auto &bubble = bubbles_[size_t(hoveredSlot_)];
    if (bubble.address.starts_with('+')) {
        tipTitle_->setText("다른 창 " + bubble.address.substr(1) + "개 더 보기");
    } else {
        const auto item = std::ranges::find(items_, bubble.address, &Item::address);
        if (item == items_.end()) return hideTooltip();
        const auto title = item->title.empty() ? item->appClass : item->title;
        tipTitle_->setText(title.empty() ? "보관한 창" : title);
    }
    const double width = std::min(std::ceil(tipTitle_->intrinsicContentSize().width) + kTipPadding * 2, double(kTipMax));
    tipTitle_->setFrame({kTipPadding, (kTipHeight - 20) / 2, width - kTipPadding * 2, 20});
    tipCard_->setFrame({onLeft() ? kTipGap : kTipMax - width, bubble.glass->center().y - kTipHeight / 2, width, kTipHeight});
    if (tipHost_->isShown()) return;
    tipCard_->setAlpha(0);
    tipHost_->show();
    View::animate(.09, 0, {uiui::AnimationCurve::EaseOut}, [this] { tipCard_->setAlpha(1); });
}

void EdgeBubblesPanel::hideTooltip() {
    tipDelay_.stop();
    hoveredSlot_ = -1;
    if (tipHost_) tipHost_->hide();
}

void EdgeBubblesPanel::setAppearance(bool light) {
    const auto style = light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark;
    if (host_) host_->setAppearance(style);
    if (tipHost_) tipHost_->setAppearance(style);
}

void EdgeBubblesPanel::setVisible(bool visible) {
    if (enabled_ == visible) return;
    enabled_ = visible;
    layout();
}

bool EdgeBubblesPanel::isVisible() const { return host_ && host_->isShown(); }

void EdgeBubblesPanel::shutdown() {
    if (!host_) return;
    if (auto *hypr = context_.services.hypr) {
        hypr->changed.disconnect(changedId_);
        hypr->event.disconnect(eventId_);
    }
    if (auto *system = context_.services.system) system->prefsChanged.disconnect(prefsId_);
    if (auto *apps = context_.services.apps) apps->iconThemeChanged.disconnect(iconsId_);
    enabled_ = false;
    host_->hide();
    hideTooltip();
    host_.reset();
    tipHost_.reset();
    root_.reset();
    bubbles_.clear();
}

} // namespace os_shell::core
