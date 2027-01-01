#include "os_shell/core/snap_preview_panel.hpp"

#include <malloc.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace os_shell::core {

namespace {

using uiui::wayland::Rect;
using uiui::wayland::Size;

struct Zone {
    std::string_view key;
    double x0, y0, x1, y1;
};

// Opposing edges share a coordinate, including on an odd-sized work area.
constexpr Zone kZones[] = {
    {"left", 0, 0, .5, 1},
    {"right", .5, 0, 1, 1},
    {"top-left", 0, 0, .5, .5},
    {"top-right", .5, 0, 1, .5},
    {"bottom-left", 0, .5, .5, 1},
    {"bottom-right", .5, .5, 1, 1},
    {"center", .17, .13, .83, .87},
    {"maximize", 0, 0, 1, 1},
    {"bubble", 0, 0, 0, 0},
};

const Zone *findZone(std::string_view key) {
    if (key == "top") key = "maximize";
    for (const auto &zone : kZones) {
        if (zone.key == key) return &zone;
    }
    return nullptr;
}

constexpr double kRadius = 20;
constexpr auto kRetire = std::chrono::milliseconds(300);

} // namespace

bool isSnapPreviewZone(std::string_view zone) { return zone == "none" || findZone(zone); }

std::optional<Rect> snapZoneRect(std::string_view name, Size output, os_services::Insets insets, bool bubbleLeft) {
    const auto *zone = findZone(name);
    if (!zone || output.width <= 0 || output.height <= 0) return std::nullopt;
    if (name == "bubble") {
        const double width = std::min(64.0, output.width - 16.0);
        const double height = std::min(180.0, output.height - 16.0);
        if (width <= 0 || height <= 0) return std::nullopt;
        return Rect{bubbleLeft ? 8 : output.width - 8 - width, (output.height - height) / 2, width, height};
    }
    const double width = double(output.width) - insets.left - insets.right;
    const double height = double(output.height) - insets.top - insets.bottom;
    if (width <= 0 || height <= 0) return std::nullopt;
    const auto x = [&](double f) { return insets.left + std::round(width * f); };
    const auto y = [&](double f) { return insets.top + std::round(height * f); };
    const double left = x(zone->x0), top = y(zone->y0);
    const double right = x(zone->x1), bottom = y(zone->y1);
    if (right <= left || bottom <= top) return std::nullopt;
    return Rect{left, top, right - left, bottom - top};
}

std::optional<Rect> snapPreviewRect(std::string_view zone, Size output, os_services::Insets insets, bool bubbleLeft) {
    auto rect = snapZoneRect(zone, output, insets, bubbleLeft);
    if (!rect || zone == "bubble") return rect;
    if (rect->width <= 2 * kScreenMargin || rect->height <= 2 * kScreenMargin) return std::nullopt;
    return Rect{rect->x + kScreenMargin, rect->y + kScreenMargin, rect->width - 2 * kScreenMargin,
                rect->height - 2 * kScreenMargin};
}

// One sheet of glass and nothing on it. It does not travel from the last zone.
class SnapPreviewPanel::RootView final : public uiui::View {
public:
    const Zone *zone = nullptr;
    os_services::Insets reserved;
    bool bubbleLeft = false;

    void build() { addSubview(sheet_); }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        const auto [w, h] = bounds().size;
        const auto rect = zone ? snapPreviewRect(zone->key, {int(w), int(h)}, reserved, bubbleLeft) : std::nullopt;
        sheet_->setHidden(!rect);
        if (rect) sheet_->setFrame({rect->x, rect->y, rect->width, rect->height});
    }

private:
    const std::shared_ptr<GlassCard> sheet_ = makeCompositorGlassCard(kRadius);
};

SnapPreviewPanel::SnapPreviewPanel(ShellContext &context)
    : context_(context), light_(context.isLight()), retire_(context.app.loop(), [this] { retire(); }) {
    if (auto *hypr = context.services.hypr) {
        changedId_ = hypr->changed.connect([this] { follow(); });
        eventId_ = hypr->event.connect([this](const auto &name, const auto &) {
            if (endsSnapPreview(name)) setZone("none");
        });
    }
}

SnapPreviewPanel::~SnapPreviewPanel() { shutdown(); }

void SnapPreviewPanel::ensureHost() {
    if (host_ || shutDown_) return;
    using namespace uiui::wayland;
    const LayerConfig config{
        .nameSpace = "os-snap-preview",
        .output = {},
        .layer = Layer::Top,
        .anchors = AnchorTop | AnchorBottom | AnchorLeft | AnchorRight,
        .size = {},
        .exclusiveZone = -1,
        .margins = {},
    };
    host_ = uiui::LinuxHost::createPanel(context_.app, config, context_.makeBackend(), [this] {
        root_ = std::make_shared<RootView>();
        root_->reserved = reserved_;
        root_->build();
        auto controller = std::make_shared<uiui::ViewController>();
        controller->setView(root_);
        return controller;
    });
    host_->surface().setInputRegion(std::vector<Rect>{});
    host_->setAdaptiveAppearance(true);
    host_->setAppearance(light_ ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void SnapPreviewPanel::setZone(const std::string &name) {
    const auto *next = findZone(name);
    if (!next) {
        zone_ = "none";
        if (root_) root_->zone = nullptr;
        if (host_ && host_->isShown()) host_->hide();
        if (host_ && !retire_.isActive()) retire_.start(kRetire);
        return;
    }
    retire_.stop();
    ensureHost();
    if (!host_) return;
    const auto *system = context_.services.system;
    const bool left = system && system->barPrefs().edge == "right";
    auto config = host_->surface().layerConfig();
    const auto *monitor = focusedMonitor(context_.services.hypr);
    config.output = monitor ? monitor->name : "";
    zone_ = name;
    if (config == host_->surface().layerConfig() && root_->zone == next && root_->bubbleLeft == left && isVisible()) return;
    host_->surface().setLayerConfig(config);
    root_->zone = next;
    root_->bubbleLeft = left;
    root_->setNeedsLayout();
    host_->show();
}

void SnapPreviewPanel::retire() {
    retire_.stop();
    if (!host_) return;
    retiredFrames_ += host_->surface().stats().presents;
    host_.reset();
    root_.reset();
    ::malloc_trim(0);
}

void SnapPreviewPanel::follow() {
    if (zone_ == "none" || shutDown_) return;
    setZone(std::string(zone_)); // draws nothing where nothing is new
}

void SnapPreviewPanel::setReserved(os_services::Insets insets) {
    reserved_ = insets;
    if (!root_) return;
    root_->reserved = insets;
    if (isVisible()) root_->setNeedsLayout();
}

void SnapPreviewPanel::setAppearance(bool light) {
    light_ = light;
    if (host_) host_->setAppearance(light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void SnapPreviewPanel::setVisible(bool visible) {
    if (!visible) setZone("none");
}

bool SnapPreviewPanel::isVisible() const { return host_ && host_->isShown(); }

void SnapPreviewPanel::shutdown() {
    if (shutDown_) return;
    shutDown_ = true;
    if (auto *hypr = context_.services.hypr) {
        hypr->changed.disconnect(changedId_);
        hypr->event.disconnect(eventId_);
    }
    setVisible(false);
    retire();
}

} // namespace os_shell::core
