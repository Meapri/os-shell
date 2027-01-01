#include "os_shell/core/edge_bubbles_panel.hpp"

#include "Vulkan/LayerRenderer.h"

#include <malloc.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace os_shell::core {
namespace {

using namespace std::chrono_literals;
using uiui::View;
using uiui::wayland::Rect;

// The tip: one line of the window's title. Its surface begins where the circles' ends, one gap away from them.
constexpr int kTipWidth = 300, kTipHeight = 28, kTipPadding = 12;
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
    : context_(context), light_(context.isLight()), tipDelay_(context.app.loop(), [this] {
          if (hoveredSlot_ >= 0) showTooltip();
          else hideTooltip();
      }), deferred_(context.app.loop()) {
    if (auto *hypr = context.services.hypr) {
        changedId_ = hypr->changed.connect([this] { sync(); });
        eventId_ = hypr->event.connect([this](const auto &name, const auto &) {
            if (name == "closewindow") sync();
        });
    }
    if (auto *system = context.services.system) prefsId_ = system->prefsChanged.connect([this] { layout(); });
    if (auto *apps = context.services.apps) {
        iconsId_ = apps->iconThemeChanged.connect([this] {
            for (auto &bubble : bubbles_) bubble.icon.clear();
            if (host_) layout();
        });
    }
    sync();
}

EdgeBubblesPanel::~EdgeBubblesPanel() { shutdown(); }

void EdgeBubblesPanel::ensureHost() {
    if (host_ || shutDown_) return;
    auto config = uiui::wayland::panels::bubbles({kWidth, kHeight});
    host_ = uiui::LinuxHost::createPanel(context_.app, config, context_.makeBackend(), [this] {
        root_ = std::make_shared<View>();
        bubbles_.resize(kSlots);
        for (size_t i = 0; i < bubbles_.size(); ++i) {
            auto &bubble = bubbles_[i];
            bubble.glass = makeCompositorGlassCard(kBubble / 2);
            bubble.glass->setHidden(true);
            root_->addSubview(bubble.glass);

            bubble.button = PillButton::create(kBubble / 2 - kPillInset);
            bubble.button->setFrame({0, 0, kBubble, kBubble});
            bubble.button->setFillInsets({kPillInset, kPillInset, kPillInset, kPillInset});
            bubble.button->onPrimary = [this, i] { press(i, false); };
            bubble.button->onSecondary = [this, i] { press(i, true); };
            bubble.button->onHover = [this, i](bool inside) { hover(i, inside); };
            bubble.glass->content()->addSubview(bubble.button);
        }
        return controllerFor(root_);
    });
    enableHover(*host_);
    host_->setAdaptiveAppearance(true);
    host_->setAppearance(light_ ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void EdgeBubblesPanel::ensureTipHost() {
    if (tipHost_ || shutDown_) return;
    auto config = uiui::wayland::panels::bubbles({kTipWidth, kHeight});
    config.nameSpace = "os-bubbles-tooltip";
    config.margins.right = kWidth;
    tipHost_ = uiui::LinuxHost::createPanel(context_.app, config, context_.makeBackend(), [this] {
        auto root = std::make_shared<View>();
        tipCard_ = makeCompositorGlassCard(kTipHeight / 2);
        root->addSubview(tipCard_);
        tipTitle_ = makeLabel(12, uiui::FontWeight::Medium);
        tipCard_->content()->addSubview(tipTitle_);
        return controllerFor(root);
    });
    tipHost_->surface().setInputRegion(std::vector<Rect>{});
    tipHost_->setAdaptiveAppearance(true);
    tipHost_->setAppearance(light_ ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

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
    if (shutDown_) return;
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
        (!host_ || !monitor || host_->surface().layerConfig().output == monitor->name)) return;
    items_ = std::move(parked);
    layout();
}

void EdgeBubblesPanel::layout() {
    if (shutDown_) return;
    if (!enabled_ || items_.empty()) {
        page_ = 0;
        hideTooltip();
        if (host_) {
            const bool wasShown = host_->isShown();
            host_->hide();
            if (wasShown) {
                if (auto *backend = dynamic_cast<uiui::wayland::IprVulkanSurfaceBackend *>(&host_->surface().output())) {
                    backend->vulkanRenderer().releaseDeviceMemory();
                }
                ::malloc_trim(0);
            }
        }
        return;
    }

    ensureHost();
    if (!host_) return;

    const bool left = onLeft();
    const auto *monitor = focusedMonitor(context_.services.hypr);
    for (auto *surface : {host_.get(), tipHost_.get()}) {
        if (!surface) continue;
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
            bubble.icon.clear();
            bubble.button->setText(address);
        }
    }
    host_->surface().setInputRegion(std::move(input));
    host_->show();
    if (hoveredSlot_ >= 0 && tipHost_ && tipHost_->isShown()) showTooltip();
}

void EdgeBubblesPanel::showIcon(Bubble &bubble, const Item &item) {
    const std::string key = item.appClass.empty() ? item.title : item.appClass;
    if (!bubble.icon.empty() && bubble.icon == key) return;
    bubble.icon = key;
    os_services::ImagePtr image;
    if (auto *apps = context_.services.apps; apps && !item.appClass.empty()) {
        const auto *app = apps->forWindowClass(item.appClass);
        if (app) image = apps->icon(*app, int(kIconSize * 2));
        if (!image) image = apps->icons().load(item.appClass, int(kIconSize * 2));
    }
    // Two pixels per point at the asked size; themes that have only another one are brought to it
    const auto pixels = image ? std::max(image->width, image->height) : 0;
    if (auto icon = rgbaImageToUiUi(image, pixels / kIconSize)) bubble.button->setImage(std::move(icon));
    else bubble.button->setText(initial(key));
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
        if (!window || !window->parked() || !clicks_.take(BubbleClicks::Clock::now())) return;
        // Any click beside a popup closes it. The strip lies above what would see this one.
        if (context_.actions.closeAllPopups) context_.actions.closeAllPopups();
        if (secondary) hypr->closeWindow(address);
        else hypr->unparkBubble(address, true);
    });
}

void EdgeBubblesPanel::hover(size_t slot, bool hovered) {
    bubbles_[slot].button->setFill(hovered ? PillButton::Fill::Faint : PillButton::Fill::None);
    if (!hovered) {
        if (hoveredSlot_ == int(slot)) {
            hoveredSlot_ = -1;
            // Bridge the gaps: from one circle to the next the tip is there at once
            if (tipHost_ && tipHost_->isShown()) tipDelay_.start(kTipBridge);
            else tipDelay_.stop();
        }
        return;
    }
    if (!isVisible()) return;
    tipDelay_.stop();
    hoveredSlot_ = int(slot);
    if (tipHost_ && tipHost_->isShown()) showTooltip();
    else tipDelay_.start(kTipRest);
}

void EdgeBubblesPanel::showTooltip() {
    if (hoveredSlot_ < 0 || !host_) return;
    ensureTipHost();
    if (!tipHost_) return;
    const bool left = onLeft();
    const auto *monitor = focusedMonitor(context_.services.hypr);
    auto tipConfig = tipHost_->surface().layerConfig();
    tipConfig.output = monitor ? monitor->name : "";
    tipConfig.anchors = left ? uiui::wayland::AnchorLeft : uiui::wayland::AnchorRight;
    tipConfig.margins = {0, left ? 0 : kWidth, 0, left ? kWidth : 0};
    if (tipConfig != tipHost_->surface().layerConfig()) tipHost_->surface().setLayerConfig(tipConfig);

    const auto &bubble = bubbles_[size_t(hoveredSlot_)];
    if (bubble.address.starts_with('+')) {
        tipTitle_->setText("다른 창 " + bubble.address.substr(1) + "개 더 보기");
    } else {
        const auto item = std::ranges::find(items_, bubble.address, &Item::address);
        if (item == items_.end()) return hideTooltip();
        const auto title = item->title.empty() ? item->appClass : item->title;
        tipTitle_->setText(title.empty() ? "보관한 창" : title);
    }
    const double width = std::min(std::ceil(tipTitle_->intrinsicContentSize().width) + kTipPadding * 2, double(kTipWidth));
    tipTitle_->setFrame({kTipPadding, (kTipHeight - 16) / 2, width - kTipPadding * 2, 16});
    tipCard_->setFrame({left ? 0 : kTipWidth - width, bubble.glass->center().y - kTipHeight / 2, width, kTipHeight});
    if (tipHost_->isShown()) return;
    tipCard_->setAlpha(0);
    tipHost_->show();
    View::animate(.09, 0, {uiui::AnimationCurve::EaseOut}, [this] { tipCard_->setAlpha(1); });
}

void EdgeBubblesPanel::hideTooltip() {
    tipDelay_.stop();
    hoveredSlot_ = -1;
    if (tipHost_) {
        const bool wasShown = tipHost_->isShown();
        tipHost_->hide();
        if (wasShown) {
            if (auto *backend = dynamic_cast<uiui::wayland::IprVulkanSurfaceBackend *>(&tipHost_->surface().output())) {
                backend->vulkanRenderer().releaseDeviceMemory();
            }
            ::malloc_trim(0);
        }
    }
}

void EdgeBubblesPanel::setAppearance(bool light) {
    light_ = light;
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
    if (shutDown_) return;
    shutDown_ = true;
    if (auto *hypr = context_.services.hypr) {
        hypr->changed.disconnect(changedId_);
        hypr->event.disconnect(eventId_);
    }
    if (auto *system = context_.services.system) system->prefsChanged.disconnect(prefsId_);
    if (auto *apps = context_.services.apps) apps->iconThemeChanged.disconnect(iconsId_);
    enabled_ = false;
    if (host_) host_->hide();
    hideTooltip();
    host_.reset();
    tipHost_.reset();
    root_.reset();
    tipCard_.reset();
    tipTitle_.reset();
    bubbles_.clear();
}

} // namespace os_shell::core
