#include "os_shell/core/snap_preview_panel.hpp"

#include <array>
#include <cmath>

namespace os_shell::core {
namespace {

struct Zone {
    std::string_view name;
    std::array<double, 4> box; // left, top, right and bottom as shares of the work area
    const char *label;
};

constexpr Zone kZones[] = {
    {"maximize", {0, 0, 1, 1}, "최대화"},
    {"left", {0, 0, 0.5, 1}, "왼쪽 절반"},
    {"right", {0.5, 0, 1, 1}, "오른쪽 절반"},
    {"top-left", {0, 0, 0.5, 0.5}, "왼쪽 위"},
    {"top-right", {0.5, 0, 1, 0.5}, "오른쪽 위"},
    {"bottom-left", {0, 0.5, 0.5, 1}, "왼쪽 아래"},
    {"bottom-right", {0.5, 0.5, 1, 1}, "오른쪽 아래"},
    {"center", {0.17, 0.13, 0.83, 0.87}, "가운데"},
};
constexpr double kRadius = 14, kOutline = 2;
constexpr double kBubbleWidth = 64, kBubbleHeight = 180, kBubbleGap = 8;

const Zone *findZone(std::string_view name) {
    if (name == "top") name = "maximize"; // older name
    for (const Zone &zone : kZones) {
        if (zone.name == name) return &zone;
    }
    return nullptr;
}

} // namespace

std::optional<uiui::wayland::Rect> snapZoneRect(
    std::string_view name, uiui::wayland::Size output, os_services::Insets reserved, bool bubbleLeft
) {
    const double x = reserved.left, y = reserved.top;
    const double width = output.width - reserved.left - reserved.right;
    const double height = output.height - reserved.top - reserved.bottom;
    if (width <= 0 || height <= 0) return std::nullopt;
    if (name == "bubble") {
        return uiui::wayland::Rect{
            bubbleLeft ? x + kBubbleGap : x + width - kBubbleGap - kBubbleWidth,
            std::round(y + (height - kBubbleHeight) / 2), kBubbleWidth, kBubbleHeight
        };
    }
    const Zone *zone = findZone(name);
    if (!zone) return std::nullopt;
    const auto round = [](double value) { return std::floor(value + 0.5); };
    const double left = round(x + width * zone->box[0]), top = round(y + height * zone->box[1]);
    const double right = round(x + width * zone->box[2]), bottom = round(y + height * zone->box[3]);
    return uiui::wayland::Rect{left, top, right - left, bottom - top};
}

bool isSnapPreviewZone(std::string_view zone) {
    return zone == "none" || zone == "bubble" || findZone(zone);
}

class SnapPreviewPanel::RootView final : public uiui::View {
public:
    std::shared_ptr<uiui::VisualEffectView> card = makeCompositorGlassCard(kRadius, uiui::GlassEffectStyle::Clear);
    std::string zone = "none";
    os_services::Insets reserved;
    bool bubbleLeft = false;

    static std::shared_ptr<RootView> create() {
        auto view = std::make_shared<RootView>();
        view->build();
        return view;
    }

protected:
    void layoutSubviews() override {
        const auto size = bounds().size;
        const auto rect =
            snapZoneRect(zone, {int32_t(std::lround(size.width)), int32_t(std::lround(size.height))}, reserved, bubbleLeft);
        card->setHidden(!rect);
        if (!rect) return;
        card->setFrame({rect->x, rect->y, rect->width, rect->height});
        wash_->setFrame({0, 0, rect->width, rect->height});
        edge_->setFrame({0, 0, rect->width, rect->height});

        const Zone *named = findZone(zone);
        chip_->setHidden(!named); // the bubble strip is too narrow for it
        if (!named) return;
        label_->setText(named->label);
        const auto text = label_->intrinsicContentSize();
        const double width = std::ceil(text.width) + 32, height = 32;
        chip_->setFrame({std::floor((rect->width - width) / 2), std::floor((rect->height - height) / 2), width, height});
        label_->setFrame({0, 0, width, height});
        chipEdge_->setFrame({0, 0, width, height});
    }

private:
    void build() {
        setUserInteractionEnabled(false);
        addSubview(card);
        // Clear glass over a plain window is nearly invisible: a breath of accent and a crisp edge.
        wash_->setBackgroundColor(ink([](bool light) {
            return ShellPalette::accent(light).withAlphaComponent(light ? 0.10f : 0.14f);
        }));
        wash_->layer()->setCornerRadius(kRadius);
        // Its own opaque plate keeps the label readable whatever is behind the glass.
        chip_->setBackgroundColor(ink([](bool light) {
            return light ? uiui::Color(1, 1, 1, 1) : uiui::Color(0.11f, 0.11f, 0.12f, 1);
        }));
        chip_->layer()->setCornerRadius(16);
        chip_->addSubview(label_);
        chip_->addSubview(chipEdge_);
        for (const auto &view : std::initializer_list<std::shared_ptr<uiui::View>>{wash_, edge_, chip_}) {
            card->contentView()->addSubview(view);
        }
    }

    std::shared_ptr<uiui::View> wash_ = std::make_shared<uiui::View>();
    std::shared_ptr<uiui::View> chip_ = std::make_shared<uiui::View>();
    std::shared_ptr<OutlineView> edge_ = std::make_shared<OutlineView>(kRadius, kOutline, ink([](bool light) {
        return ShellPalette::accent(light).withAlphaComponent(0.75f);
    }));
    std::shared_ptr<OutlineView> chipEdge_ = std::make_shared<OutlineView>(16, 1, ink(ShellPalette::hairline));
    std::shared_ptr<uiui::Label> label_ =
        makeLabel(13, uiui::FontWeight::Semibold, ShellPalette::inkPrimary, uiui::TextAlignment::Center);
};

SnapPreviewPanel::SnapPreviewPanel(ShellContext &context) : context_(context) {
    using namespace uiui::wayland;
    host_ = uiui::LinuxHost::createPanel(
        context.app,
        {.nameSpace = "os-snap-preview",
         .output = {},
         .layer = Layer::Top,
         .anchors = AnchorTop | AnchorBottom | AnchorLeft | AnchorRight,
         .size = {0, 0},
         .exclusiveZone = -1, // zones are measured from the output's edges; `reserved` holds the bar
         .margins = {},
         .keyboard = KeyboardInteractivity::None},
        context.makeBackend(),
        [this] {
            root_ = RootView::create();
            auto controller = std::make_shared<uiui::ViewController>();
            controller->setView(root_);
            return controller;
        }
    );
    applyPanelProfile(*host_, root_->card, GlassProfile::Clear);
    host_->surface().setInputRegion(std::vector<Rect>{});
    host_->setAppearance(context.uiStyle());
}

SnapPreviewPanel::~SnapPreviewPanel() {
    shutdown();
}

void SnapPreviewPanel::setZone(const std::string &wanted) {
    if (!host_) return;
    const std::string zone = isSnapPreviewZone(wanted) ? wanted : "none";
    if (zone == zone_) return;
    zone_ = zone;
    if (zone == "none") {
        host_->hide();
        root_->zone = "none";
        return;
    }
    const auto *system = context_.services.system;
    root_->bubbleLeft = system && system->barPrefs().edge == "right"; // where EdgeBubblesPanel is
    root_->zone = zone;
    root_->setNeedsLayout();
    const bool appears = !host_->isShown();
    if (const auto *monitor = focusedMonitor(context_.services.hypr); monitor && appears) {
        auto config = host_->surface().layerConfig();
        config.output = monitor->name;
        host_->surface().setLayerConfig(config);
    }
    uiui::View::performWithoutAnimation([&] { root_->card->setAlpha(appears ? 0 : 0.5); });
    host_->show();
    uiui::View::animate(0.12, 0, uiui::AnimationCurve::EaseOut, [this] { root_->card->setAlpha(1); });
}

void SnapPreviewPanel::setReserved(os_services::Insets reserved) {
    if (!root_) return;
    root_->reserved = reserved;
    root_->setNeedsLayout();
}

void SnapPreviewPanel::setAppearance(bool lightMode) {
    if (host_) host_->setAppearance(lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void SnapPreviewPanel::setVisible(bool visible) {
    if (!visible) setZone("none");
}

bool SnapPreviewPanel::isVisible() const {
    return host_ && host_->isShown();
}

void SnapPreviewPanel::shutdown() {
    zone_ = "none";
    host_.reset();
    root_.reset();
}

} // namespace os_shell::core
