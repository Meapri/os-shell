#include "os_shell/core/edge_bubbles_panel.hpp"

#include "os_services/paths.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace os_shell::core {
namespace {

constexpr double kIcon = 28;
constexpr double kInset = (EdgeBubblesPanel::kWidth - EdgeBubblesPanel::kBubble) / 2.0;
constexpr uiui::wayland::Size kTip{288, EdgeBubblesPanel::kHeight};
constexpr double kTipHeight = 46, kTipPadding = 14, kTipMaxText = 248;
constexpr auto kTipDelay = std::chrono::milliseconds(220);
constexpr uint32_t kSideAnchors = uiui::wayland::AnchorLeft | uiui::wayland::AnchorRight;

std::string firstLetter(const std::string &text) {
    if (text.empty()) return "?";
    size_t length = 1;
    while (length < text.size() && (uint8_t(text[length]) & 0xC0) == 0x80) ++length;
    std::string letter = text.substr(0, length);
    if (length == 1 && letter[0] >= 'a' && letter[0] <= 'z') letter[0] = char(letter[0] - 'a' + 'A');
    return letter;
}

std::string oneLine(std::string text) {
    std::ranges::replace_if(text, [](char c) { return c == '\n' || c == '\r' || c == '\t'; }, ' ');
    return text;
}

} // namespace

EdgeBubblesPanel::EdgeBubblesPanel(ShellContext &context)
    : context_(context), tipDelay_(context.app.loop(), [this] { showTooltip(); }), deferred_(context.app.loop()) {
    using namespace uiui::wayland;
    host_ = uiui::LinuxHost::createPanel(
        context.app, panels::bubbles({kWidth, kHeight}), context.makeBackend(), [this] {
            root_ = std::make_shared<uiui::View>();
            for (size_t slot = 0; slot < size_t(kSlots); ++slot) {
                Bubble bubble;
                bubble.glass = makeCompositorGlassCard(kBubble / 2.0);
                bubble.glass->setHidden(true);
                bubble.button = PressableView::create(kBubble / 2.0);
                bubble.button->setFrame({0, 0, double(kBubble), double(kBubble)});
                bubble.button->setFill(
                    {.rest = uiui::Color::clear(),
                     .hovered = ink(ShellPalette::surfaceHover),
                     .pressed = ink([](bool light) {
                         return light ? uiui::Color(0, 0, 0, 0.16f) : uiui::Color(1, 1, 1, 0.24f);
                     })}
                );
                bubble.button->onPrimary = [this, slot] { press(slot, false); };
                bubble.button->onSecondary = [this, slot] { press(slot, true); };
                bubble.button->onHover = [this, slot](bool hovered) { hover(slot, hovered); };
                const double inset = (kBubble - kIcon) / 2;
                bubble.icon = std::make_shared<uiui::ImageView>();
                bubble.icon->setFrame({inset, inset, kIcon, kIcon});
                bubble.icon->setUserInteractionEnabled(false);
                bubble.letter = makeLabel(
                    16, uiui::FontWeight::Semibold, ShellPalette::inkPrimary, uiui::TextAlignment::Center
                );
                bubble.letter->setFrame({0, 0, double(kBubble), double(kBubble)});
                bubble.button->addSubview(bubble.icon);
                bubble.button->addSubview(bubble.letter);
                bubble.glass->contentView()->addSubview(bubble.button);
                root_->addSubview(bubble.glass);
                bubbles_.push_back(std::move(bubble));
            }
            auto controller = std::make_shared<uiui::ViewController>();
            controller->setView(root_);
            return controller;
        }
    );
    for (const Bubble &bubble : bubbles_) applyPanelProfile(*host_, bubble.glass, GlassProfile::Clear);
    enableHover(*host_);
    host_->setAppearance(context.uiStyle());

    // Beside the wall and just as tall, so both agree on where a circle is. A surface of its own: the wall
    // would have to be five times as wide for something that is hardly ever there.
    LayerConfig tip = panels::bubbles(kTip);
    tip.nameSpace = "os-bubbles-tooltip";
    tip.margins.right = kWidth;
    tipHost_ = uiui::LinuxHost::createPanel(context.app, tip, context.makeBackend(), [this] {
        auto root = std::make_shared<uiui::View>();
        root->setUserInteractionEnabled(false);
        tipCard_ = makeCompositorGlassCard(12);
        tipTitle_ = makeLabel(13, uiui::FontWeight::Semibold, ShellPalette::inkPrimary);
        tipHint_ = makeLabel(11, uiui::FontWeight::Medium, ShellPalette::inkSecondary);
        tipVeil_ = makeTextVeil(12);
        tipCard_->contentView()->addSubview(tipVeil_);
        tipCard_->contentView()->addSubview(tipTitle_);
        tipCard_->contentView()->addSubview(tipHint_);
        root->addSubview(tipCard_);
        auto controller = std::make_shared<uiui::ViewController>();
        controller->setView(root);
        return controller;
    });
    applyPanelProfile(*tipHost_, tipCard_, GlassProfile::Clear);
    tipHost_->surface().setInputRegion(std::vector<Rect>{});
    tipHost_->setAppearance(context.uiStyle());

    if (auto *hypr = context.services.hypr) {
        changedId_ = hypr->changed.connect([this] { sync(); });
        // The service forgets a closed window before it compares, and then sees no change to announce
        eventId_ = hypr->event.connect([this](const std::string &name, const std::string &) {
            if (name == "closewindow") sync();
        });
    }
    if (auto *system = context.services.system) prefsId_ = system->prefsChanged.connect([this] { layout(); });
    if (auto *apps = context.services.apps) {
        iconsId_ = apps->iconThemeChanged.connect([this] {
            for (Bubble &bubble : bubbles_) bubble.icon_.clear();
            layout();
        });
    }
    layout();
    sync();
}

EdgeBubblesPanel::~EdgeBubblesPanel() {
    shutdown();
}

bool EdgeBubblesPanel::onLeft() const {
    const auto *system = context_.services.system;
    return system && system->barPrefs().edge == "right"; // out of the bar's way
}

std::vector<std::string> EdgeBubblesPanel::slots() const {
    std::vector<std::string> out;
    for (const Bubble &bubble : bubbles_) {
        if (!bubble.address.empty()) out.push_back(bubble.address);
    }
    return out;
}

void EdgeBubblesPanel::sync() {
    std::vector<Item> next;
    if (const auto *hypr = context_.services.hypr) {
        for (const auto *window : hypr->bubbleWindows()) {
            next.push_back({window->address, window->appClass, window->title});
        }
    }
    if (next == items_ && !next.empty() == host_->isShown()) return;
    items_ = std::move(next);
    layout();
}

void EdgeBubblesPanel::layout() {
    if (!host_) return;
    if (items_.empty() || !enabled_) {
        hideTooltip();
        hoveredSlot_ = -1;
        page_ = 0;
        host_->hide();
        for (Bubble &bubble : bubbles_) {
            bubble.address.clear();
            if (!bubble.icon_.empty() || bubble.icon->image()) {
                bubble.icon_.clear();
                bubble.icon->setImage(nullptr);
            }
            bubble.icon->setHidden(true);
            bubble.button->resetInteraction();
        }
        return;
    }

    const bool left = onLeft();
    for (auto *host : {host_.get(), tipHost_.get()}) {
        auto config = host->surface().layerConfig();
        config.anchors = (config.anchors & ~kSideAnchors)
                         | (left ? uiui::wayland::AnchorLeft : uiui::wayland::AnchorRight);
        if (host == tipHost_.get()) {
            config.margins.left = left ? kWidth : 0;
            config.margins.right = left ? 0 : kWidth;
        }
        host->surface().setLayerConfig(config);
    }

    // With more windows than circles, the last circle leads to the rest
    const bool pages = items_.size() > size_t(kSlots);
    const size_t perPage = pages ? size_t(kSlots) - 1 : size_t(kSlots);
    if (page_ * perPage >= items_.size()) page_ = 0;
    const size_t first = page_ * perPage;
    const size_t shown = std::min(items_.size() - first, perPage);
    const size_t circles = shown + (pages ? 1 : 0);
    const double height = double(circles) * (kBubble + kGap) - kGap;
    const double top = std::floor((kHeight - height) / 2);
    for (size_t slot = 0; slot < bubbles_.size(); ++slot) {
        Bubble &bubble = bubbles_[slot];
        bubble.glass->setHidden(slot >= circles);
        if (slot >= circles) {
            bubble.address.clear();
            if (!bubble.icon_.empty() || bubble.icon->image()) {
                bubble.icon_.clear();
                bubble.icon->setImage(nullptr);
            }
            bubble.icon->setHidden(true);
            bubble.button->resetInteraction();
            continue;
        }
        bubble.glass->setFrame({kInset, top + double(slot) * (kBubble + kGap), double(kBubble), double(kBubble)});
        if (slot < shown) {
            bubble.address = items_[first + slot].address;
            showIcon(bubble, items_[first + slot]);
        } else {
            bubble.address = "+" + std::to_string(items_.size() - shown);
            if (!bubble.icon_.empty() || bubble.icon->image()) {
                bubble.icon_.clear();
                bubble.icon->setImage(nullptr);
            }
            bubble.icon->setHidden(true);
            bubble.letter->setHidden(false);
            bubble.letter->setText(bubble.address);
        }
    }
    host_->surface().setInputRegion(std::vector<uiui::wayland::Rect>{{kInset, top, double(kBubble), height}});
    if (tipHost_->isShown()) {
        hoveredSlot_ >= 0 && size_t(hoveredSlot_) < circles ? showTooltip() : hideTooltip();
    }
    host_->show();
}

void EdgeBubblesPanel::showIcon(Bubble &bubble, const Item &item) {
    const std::string key = item.appClass + "\n" + firstLetter(item.title);
    if (bubble.icon_ == key) return;
    bubble.icon_ = key;
    std::shared_ptr<const uiui::Image> image;
    if (auto *apps = context_.services.apps) {
        // Drawn for the output's pixels
        const double scale = std::max(1.0, root_->traitCollection().displayScale);
        const int size = int(std::ceil(kIcon * scale));
        const auto *app = apps->forWindowClass(item.appClass);
        auto pixels = app ? apps->icon(*app, size) : nullptr;
        if (!pixels && !item.appClass.empty()) {
            pixels = apps->icons().loadFirst({item.appClass, os_services::toLowerAscii(item.appClass)}, size);
        }
        image = rgbaImageToUiUi(pixels, pixels ? pixels->width / kIcon : 1);
    }
    bubble.icon->setHidden(!image);
    bubble.icon->setImage(image);
    bubble.letter->setHidden(bool(image));
    bubble.letter->setText(firstLetter(item.appClass.empty() ? item.title : item.appClass));
}

void EdgeBubblesPanel::press(size_t slot, bool secondary) {
    const std::string address = bubbles_.at(slot).address;
    if (address.empty()) return;
    hideTooltip();
    if (address.starts_with('+')) {
        if (secondary) return;
        ++page_;
        // Not while the circle under the pointer is handling its click
        deferred_.post([this] { layout(); });
        return;
    }
    auto *hypr = context_.services.hypr;
    if (!hypr) return;
    secondary ? hypr->closeWindow(address) : hypr->unparkBubble(address, true);
}

// ---- Tooltip ----

void EdgeBubblesPanel::hover(size_t slot, bool hovered) {
    if (hovered) {
        hoveredSlot_ = int(slot);
        // Moving on to the next circle needs no second wait
        tipHost_->isShown() ? showTooltip() : tipDelay_.start(kTipDelay);
    } else if (hoveredSlot_ == int(slot)) {
        hoveredSlot_ = -1;
        tipDelay_.stop();
        // The next circle's enter may follow right behind
        deferred_.post([this] {
            if (hoveredSlot_ < 0) hideTooltip();
        });
    }
}

void EdgeBubblesPanel::showTooltip() {
    if (!host_ || !host_->isShown() || hoveredSlot_ < 0) return;
    const Bubble &bubble = bubbles_.at(size_t(hoveredSlot_));
    if (bubble.address.empty()) return hideTooltip();
    if (bubble.address.starts_with('+')) {
        tipTitle_->setText("보관한 창 " + std::to_string(items_.size()) + "개");
        tipHint_->setText("클릭: 다음 창 보기");
    } else {
        const auto item = std::ranges::find(items_, bubble.address, &Item::address);
        if (item == items_.end()) return hideTooltip();
        tipTitle_->setText(oneLine(item->title.empty() ? item->appClass : item->title));
        tipHint_->setText("클릭: 꺼내기 · 우클릭: 닫기");
    }
    const double text = std::clamp(
        std::ceil(std::max(tipTitle_->intrinsicContentSize().width, tipHint_->intrinsicContentSize().width)), 40.0,
        kTipMaxText
    );
    const double width = text + 2 * kTipPadding;
    const auto glass = bubble.glass;
    const double middle = glass->center().y;
    tipCard_->setFrame({onLeft() ? 0 : kTip.width - width, std::round(middle - kTipHeight / 2), width, kTipHeight});
    tipVeil_->setFrame({0, 0, width, kTipHeight});
    tipTitle_->setFrame({kTipPadding, 6, text, 18});
    tipHint_->setFrame({kTipPadding, 24, text, 15});
    tipHost_->show();
}

void EdgeBubblesPanel::hideTooltip() {
    tipDelay_.stop();
    if (tipHost_) tipHost_->hide();
}

// ---- Panel ----

void EdgeBubblesPanel::setAppearance(bool lightMode) {
    const auto style = lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark;
    if (host_) host_->setAppearance(style);
    if (tipHost_) tipHost_->setAppearance(style);
}

void EdgeBubblesPanel::setVisible(bool visible) {
    if (enabled_ == visible) return;
    enabled_ = visible;
    layout();
}

bool EdgeBubblesPanel::isVisible() const {
    return host_ && host_->isShown();
}

void EdgeBubblesPanel::shutdown() {
    if (!host_) return;
    if (auto *hypr = context_.services.hypr) {
        hypr->changed.disconnect(changedId_);
        hypr->event.disconnect(eventId_);
    }
    if (auto *system = context_.services.system) system->prefsChanged.disconnect(prefsId_);
    if (auto *apps = context_.services.apps) apps->iconThemeChanged.disconnect(iconsId_);
    tipDelay_.stop();
    tipHost_.reset();
    host_.reset();
}

} // namespace os_shell::core
