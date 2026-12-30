#include "os_shell/core/ui_helpers.hpp"

#include "Path/Path.h"
#include "Scene/ImageContent.h"
#include "Scene/ShapeLayer.h"
#include "UiUi/Events/EventDispatcher.h"

#include <algorithm>
#include <cmath>

namespace os_shell::core {
namespace {

inline uint8_t multiply(uint8_t value, uint8_t alpha) {
    const unsigned product = unsigned(value) * alpha + 128;
    return uint8_t((product + (product >> 8)) >> 8);
}

void convertRgbaRowToPremulBgra(
    const uint8_t *src, uint8_t *dst, size_t count, bool premultiplied, bool opaque
) {
    const size_t bytes = count * 4;
    if (opaque) {
        for (size_t at = 0; at < bytes; at += 4) {
            dst[at] = src[at + 2];
            dst[at + 1] = src[at + 1];
            dst[at + 2] = src[at];
            dst[at + 3] = 255;
        }
        return;
    }
    if (premultiplied) {
        for (size_t at = 0; at < bytes; at += 4) {
            const uint8_t alpha = src[at + 3];
            // A premultiplied channel above its alpha is not a color
            dst[at] = std::min(src[at + 2], alpha);
            dst[at + 1] = std::min(src[at + 1], alpha);
            dst[at + 2] = std::min(src[at], alpha);
            dst[at + 3] = alpha;
        }
        return;
    }
    for (size_t at = 0; at < bytes; at += 4) {
        const uint8_t alpha = src[at + 3];
        dst[at] = multiply(src[at + 2], alpha);
        dst[at + 1] = multiply(src[at + 1], alpha);
        dst[at + 2] = multiply(src[at], alpha);
        dst[at + 3] = alpha;
    }
}

// Converts on demand from the shared RGBA image into IPR's staging buffer (premultiplied BGRA8),
// avoiding a permanent duplicate BGRA8 copy in CPU RAM alongside cached service images.
class PixelSource final : public ipr::ImageSource {
public:
    PixelSource(os_services::ImagePtr img, size_t width, size_t height, bool opaque)
        : img_(std::move(img)), width_(width), height_(height), opaque_(opaque) {}

    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool isOpaque() const override { return opaque_; }

    // A raster may be larger than the image, which then lies in its corner
    bool rasterize(size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels) const override {
        const size_t srcBytes = width_ * height_ * 4;
        if (!img_ || img_->pixels.size() < srcBytes || contentSize != pixelSize() || width < width_ || height < height_) {
            return false;
        }
        const size_t dstBytes = width * height * 4;
        if (width == width_ && height == height_) {
            pixels.resize(dstBytes);
            convertRgbaRowToPremulBgra(img_->pixels.data(), pixels.data(), width_ * height_, img_->premultiplied, opaque_);
            return true;
        }
        pixels.assign(dstBytes, 0);
        for (size_t row = 0; row < height_; ++row) {
            convertRgbaRowToPremulBgra(
                img_->pixels.data() + row * width_ * 4, pixels.data() + row * width * 4, width_, img_->premultiplied,
                opaque_
            );
        }
        return true;
    }

    bool rasterizeRegion(ipr::Rect region, std::vector<uint8_t> &pixels) const override {
        const size_t srcBytes = width_ * height_ * 4;
        const size_t x = size_t(region.origin.x), y = size_t(region.origin.y);
        const size_t rw = size_t(region.size.width), rh = size_t(region.size.height);
        if (!img_ || img_->pixels.size() < srcBytes || x > width_ || rw > width_ - x || y > height_ || rh > height_ - y) {
            return false;
        }
        pixels.resize(rw * rh * 4);
        for (size_t row = 0; row < rh; ++row) {
            convertRgbaRowToPremulBgra(
                img_->pixels.data() + ((y + row) * width_ + x) * 4, pixels.data() + row * rw * 4, rw,
                img_->premultiplied, opaque_
            );
        }
        return true;
    }

private:
    os_services::ImagePtr img_;
    size_t width_, height_;
    bool opaque_;
};

} // namespace

std::shared_ptr<const uiui::Image> rgbaImageToUiUi(const os_services::ImagePtr &img, double scale) {
    if (!img || img->width <= 0 || img->height <= 0 || !(scale > 0) || !std::isfinite(scale)) return nullptr;
    const size_t width = size_t(img->width), height = size_t(img->height);
    const size_t bytes = width * height * 4;
    if (img->pixels.size() < bytes) return nullptr;

    uint8_t alphaAnd = 255;
    const uint8_t *src = img->pixels.data();
    for (size_t at = 3; at < bytes; at += 4) {
        alphaAnd &= src[at];
    }
    const bool opaque = alphaAnd == 255;
    return uiui::Image::fromSource(std::make_shared<PixelSource>(img, width, height, opaque), scale);
}

// ---- Glass ----

std::shared_ptr<uiui::VisualEffectView> makeCompositorGlassCard(double radius, uiui::GlassEffectStyle style) {
    // A tint would keep it with UiUi: the compositor only draws untinted glass.
    auto card = std::make_shared<uiui::VisualEffectView>(uiui::GlassEffect::effectWithStyle(style));
    card->setContinuousCornerRadius(radius);
    return card;
}

void applyPanelProfile(
    uiui::LinuxHost &host,
    const std::shared_ptr<uiui::VisualEffectView> &card,
    uiui::wayland::GlassProfile profile
) {
    if (card) host.setGlassProfile(card, profile);
}

void enableHover(uiui::LinuxHost &host) {
    const auto &scene = host.windowScene();
    // The arbiter draws the pointer. It is made at the first hover and would not know of an earlier lock.
    host.contentWindow()->eventDispatcher()->pointerArbiter();
    scene->setPointerLocked(true);
    scene->setDrawsPointer(true);
}

std::shared_ptr<uiui::View> makeTextVeil(double radius) {
    auto veil = std::make_shared<uiui::View>();
    veil->setUserInteractionEnabled(false);
    veil->setBackgroundColor(ink([](bool light) {
        return light ? uiui::Color(1, 1, 1, 0.10f) : uiui::Color(0.09f, 0.09f, 0.10f, 0.32f);
    }));
    veil->layer()->setCornerRadius(radius);
    return veil;
}

// ---- Ink ----

uiui::Color ink(uiui::Color (*color)(bool light)) {
    return uiui::Color::dynamic([color](const uiui::TraitCollection &traits) {
        return color(traits.userInterfaceStyle != uiui::UserInterfaceStyle::Dark);
    });
}

std::shared_ptr<uiui::Label> makeLabel(
    double pointSize, uiui::FontWeight weight, uiui::Color (*color)(bool light), uiui::TextAlignment alignment
) {
    auto label = std::make_shared<uiui::Label>();
    label->setFont(uiui::Font::systemFont(pointSize, weight));
    label->setTextColor(ink(color));
    label->setTextAlignment(alignment);
    label->setUserInteractionEnabled(false);
    return label;
}

void setSymbol(uiui::ImageView &view, std::string_view name, double pointSize, uiui::ImageSymbolWeight weight) {
    auto configuration = uiui::ImageSymbolConfiguration::withPointSize(pointSize, weight);
    configuration.displayScale = view.traitCollection().displayScale;
    const auto image = uiui::Image::systemNamed(name, configuration);
    view.setImage(image ? image->withRenderingMode(uiui::ImageRenderingMode::AlwaysTemplate) : nullptr);
}

std::shared_ptr<uiui::ImageView> makeSymbolView(
    std::string_view name, double pointSize, uiui::Color (*color)(bool light), uiui::ImageSymbolWeight weight
) {
    auto view = std::make_shared<uiui::ImageView>();
    view->setContentGravity(ipr::ContentGravity::Center);
    view->setTintColor(ink(color));
    view->setUserInteractionEnabled(false);
    setSymbol(*view, name, pointSize, weight);
    return view;
}

// ---- Views ----

OutlineView::OutlineView(double radius, double width, uiui::Color color)
    : shape_(std::make_shared<ipr::ShapeLayer>()), radius_(radius), width_(width), color_(std::move(color)) {
    setUserInteractionEnabled(false);
    shape_->setFills(false);
    shape_->setStroke(ipr::path::StrokeStyle{.width = width_});
    layer()->addSublayer(shape_);
}

void OutlineView::setOutlineColor(uiui::Color color) {
    color_ = std::move(color);
    update();
}

void OutlineView::update() {
    shape_->setStrokeColor(color_.components(traitCollection()));
}

void OutlineView::layoutSubviews() {
    const auto bounds = this->bounds();
    if (shape_->bounds().size != bounds.size && bounds.size.width > width_ && bounds.size.height > width_) {
        const ipr::Rect box{0, 0, bounds.size.width, bounds.size.height};
        const double inset = width_ / 2;
        shape_->setBounds(box);
        shape_->setPosition({box.size.width / 2, box.size.height / 2});
        shape_->setPath(ipr::Path::roundedRectangle(
                            {inset, inset, box.size.width - width_, box.size.height - width_},
                            std::max(radius_ - inset, 0.0)
        )
                            .data());
    }
    update();
}

void OutlineView::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    update();
}

std::shared_ptr<PressableView> PressableView::create(double cornerRadius) {
    auto view = std::make_shared<PressableView>();
    view->layer()->setCornerRadius(cornerRadius);
    auto hover = std::make_shared<PanelHoverRecognizer>();
    hover->addTarget(view, &PressableView::hoverDidChange);
    view->addGestureRecognizer(hover);
    return view;
}

void PressableView::setFill(Fill fill) {
    fill_ = std::move(fill);
    updateFill();
}

void PressableView::setLit(bool lit) {
    lit_ = lit;
    updateFill();
}

void PressableView::resetInteraction() {
    hovered_ = pressed_ = inside_ = false;
    updateFill();
}

void PressableView::updateFill() {
    setBackgroundColor(pressed_ && inside_ ? fill_.pressed : hovered_ || lit_ ? fill_.hovered : fill_.rest);
}

void PressableView::hoverDidChange(uiui::HoverGestureRecognizer &recognizer) {
    const auto state = recognizer.state();
    const bool hovered = state == uiui::GestureState::Began || state == uiui::GestureState::Changed;
    if (hovered == hovered_) return;
    hovered_ = hovered;
    updateFill();
    if (onHover) onHover(hovered);
}

void PressableView::touchesBegan(const uiui::Touches &, const uiui::Event &event) {
    pressed_ = inside_ = true;
    button_ = event.buttonMask();
    updateFill();
}

void PressableView::touchesMoved(const uiui::Touches &touches, const uiui::Event &) {
    if (touches.empty()) return;
    const auto point = touches.front()->locationInView(shared_from_this());
    const bool inside = point && pointInside(*point);
    if (inside != inside_) {
        inside_ = inside;
        updateFill();
    }
}

void PressableView::touchesEnded(const uiui::Touches &touches, const uiui::Event &event) {
    touchesMoved(touches, event);
    const bool clicked = pressed_ && inside_;
    pressed_ = inside_ = false;
    updateFill();
    if (!clicked) return;
    // A finger has no button
    const bool secondary = (button_ & uiui::EventButtonMask::Secondary) != uiui::EventButtonMask::None;
    const auto handler = secondary ? onSecondary : onPrimary;
    if (handler) handler();
}

void PressableView::touchesCancelled(const uiui::Touches &, const uiui::Event &) {
    pressed_ = inside_ = false;
    updateFill();
}

// ---- Outputs ----

MonitorRect logicalRect(const os_services::HyprMonitor &monitor) {
    const double scale = monitor.scale > 0 ? monitor.scale : 1;
    int width = int(std::lround(monitor.width / scale)), height = int(std::lround(monitor.height / scale));
    if (monitor.transform % 2 == 1) std::swap(width, height);
    return {monitor.x, monitor.y, width, height};
}

const os_services::HyprMonitor *focusedMonitor(const os_services::HyprlandService *hypr) {
    if (!hypr) return nullptr;
    const auto &monitors = hypr->monitors();
    const auto found = std::ranges::find_if(monitors, &os_services::HyprMonitor::focused);
    return found != monitors.end() ? &*found : monitors.empty() ? nullptr : &monitors.front();
}

void DeferredCalls::post(std::function<void()> task) {
    loop_.post([alive = std::weak_ptr<int>(alive_), task = std::move(task)] {
        if (alive.lock()) task();
    });
}

} // namespace os_shell::core
