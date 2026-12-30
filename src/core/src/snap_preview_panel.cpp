#include "os_shell/core/snap_preview_panel.hpp"

#include <algorithm>
#include <cmath>

namespace os_shell::core {

uiui::Color support(bool light); // ui_helpers.cpp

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

constexpr double kLine = 2, kPixel = 2.0 / 3, kInnerRadius = 20;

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

// The outline of the place itself, to the pixel, and nothing in it: no glass, no tag, no travel from the last
// zone. It ends exactly on the edge. The line lies on whatever the desktop shows there, so the opposite tone runs
// along both its sides, one physical pixel wide.
class SnapPreviewPanel::RootView final : public uiui::View {
public:
    const Zone *zone = nullptr;
    os_services::Insets reserved;
    bool bubbleLeft = false;

    void build() {
        addSubview(ground_);
        addSubview(line_);
    }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        const auto [w, h] = bounds().size;
        const auto rect = zone ? snapZoneRect(zone->key, {int(w), int(h)}, reserved, bubbleLeft) : std::nullopt;
        ground_->setHidden(!rect);
        line_->setHidden(!rect);
        if (!rect) return;
        const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
        const auto edge = [&](double x) { return std::round(x * scale) / scale; };
        const double left = edge(rect->x), top = edge(rect->y);
        const ipr::Rect box{left, top, edge(rect->x + rect->width) - left, edge(rect->y + rect->height) - top};
        ground_->setFrame(box);
        line_->setFrame({left + kPixel, top + kPixel, box.size.width - kPixel * 2, box.size.height - kPixel * 2});
    }

private:
    const std::shared_ptr<OutlineView> line_ =
        std::make_shared<OutlineView>(kInnerRadius + kLine, kLine, ink(ShellPalette::accent));
    const std::shared_ptr<OutlineView> ground_ =
        std::make_shared<OutlineView>(kInnerRadius + kLine + kPixel, kLine + kPixel * 2, ink(support));
};

SnapPreviewPanel::SnapPreviewPanel(ShellContext &context) : context_(context) {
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
    host_ = uiui::LinuxHost::createPanel(context.app, config, context.makeBackend(), [this] {
        root_ = std::make_shared<RootView>();
        root_->build();
        auto controller = std::make_shared<uiui::ViewController>();
        controller->setView(root_);
        return controller;
    });
    host_->surface().setInputRegion(std::vector<Rect>{});
    setAppearance(context.isLight());
}

SnapPreviewPanel::~SnapPreviewPanel() { shutdown(); }

void SnapPreviewPanel::setZone(const std::string &name) {
    if (!host_) return;
    const auto *next = findZone(name);
    if (!next) {
        zone_ = "none";
        root_->zone = nullptr;
        host_->hide();
        return;
    }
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

void SnapPreviewPanel::setReserved(os_services::Insets insets) {
    if (!root_) return;
    root_->reserved = insets;
    if (isVisible()) root_->setNeedsLayout();
}

void SnapPreviewPanel::setAppearance(bool light) {
    if (host_) host_->setAppearance(light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void SnapPreviewPanel::setVisible(bool visible) {
    if (!visible) setZone("none");
}

bool SnapPreviewPanel::isVisible() const { return host_ && host_->isShown(); }

void SnapPreviewPanel::shutdown() {
    setVisible(false);
    host_.reset();
    root_.reset();
}

} // namespace os_shell::core
