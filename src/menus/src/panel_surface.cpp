#include "panel_surface.hpp"

#include "kit.hpp"
#include "os_shell/bar/bar_model.hpp"

#include "UiUi/Events/EventDispatcher.h"

#include <malloc.h>

namespace os_shell::menus {

using namespace uiui;
using namespace std::chrono_literals;

namespace {
constexpr double kSmall = 0.96;
// The compositor gives the focus back when the layer is gone; a focus request has to come later.
constexpr auto kFocusDelay = 30ms;
} // namespace

wayland::Size focusedOutput(const ShellContext &context) {
    auto outputs = context.app.outputs();
    // A new one is announced before its size is
    std::erase_if(outputs, [](const auto &output) { return output.size.width <= 0 || output.size.height <= 0; });
    if (const auto *hypr = context.services.hypr)
        for (const auto &monitor : hypr->monitors())
            for (const auto &output : outputs)
                if (monitor.focused && output.name == monitor.name) return output.size;
    return outputs.empty() ? wayland::Size{1280, 800} : outputs.front().size;
}

double roomBesideBar(const ShellContext &context) {
    const auto *system = context.services.system;
    const auto edge = system ? system->barPrefs().edge : std::string();
    const bool side = edge == "left" || edge == "right";
    return focusedOutput(context).height - (side ? 0 : bar::barDepth(false)) - 2 * kMargin;
}

PanelSurface::PanelSurface(
    ShellContext &context, wayland::LayerConfig config, const std::function<void(View &)> &build,
    std::optional<Entrance> entrance
)
    : context_(context), config_(std::move(config)), deadline_(context.app.loop(), [this] { finishHiding(); }),
      afterTimer_(context.app.loop(), [this] {
          for (const auto &task : std::exchange(after_, {})) task();
          scheduleIdle();
      }),
      light_(context.isLight()), entrance_(entrance) {
    host_ = LinuxHost::createPanel(context.app, config_, context.makeBackend(), [&] {
        auto root = std::make_shared<View>();
        content_ = std::make_shared<View>();
        const ipr::Rect bounds{0, 0, double(config_.size.width), double(config_.size.height)};
        root->setFrame(bounds);
        content_->setFrame(bounds);
        root->addSubview(content_);
        auto controller = std::make_shared<ViewController>();
        controller->setView(root);
        return controller;
    });
    host_->setAppearance(light_ ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
    host_->setAdaptiveAppearance(true);
    // UiUi drops every hover of a scene that does not draw the pointer itself, and LinuxHost leaves that to the
    // compositor. With a locked pointer it draws none, and still tells recognizers that ask for it.
    // The arbiter, which would draw it, only knows of a lock that is newer than itself.
    host_->contentWindow()->eventDispatcher()->pointerArbiter();
    host_->windowScene()->setPointerLocked(true);
    host_->windowScene()->setDrawsPointer(true);
    build(*content_);
    host_->setClosedHandler([this] {
        presented_ = false;
        ++generation_;
        deadline_.stop();
        if (onClosed) onClosed();
        scheduleIdle();
    });
    if (auto *system = context.services.system)
        themeListener_ = system->themeChanged.connect([this] { setAppearance(context_.isLight()); });
}

PanelSurface::~PanelSurface() {
    *alive_ = false;
    if (auto *system = context_.services.system) system->themeChanged.disconnect(themeListener_);
}

double PanelSurface::displayScale() const {
    const double scale = host_->contentWindow()->traitCollection().displayScale;
    return scale > 0 ? scale : 1;
}

void PanelSurface::post(std::function<void()> task) {
    context_.app.loop().post([alive = std::weak_ptr(alive_), task = std::move(task)] {
        if (const auto living = alive.lock(); living && *living) task();
    });
}

void PanelSurface::setInputRegion(std::optional<std::vector<wayland::Rect>> region) {
    region_ = std::move(region);
    if (presented_) host_->surface().setInputRegion(region_);
}

void PanelSurface::setAppearance(bool light) {
    light_ = light;
    if (host_) host_->setAppearance(light_ ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
}

// A little smaller, with the side towards the bar where it was
ipr::Transform3D PanelSurface::away() const {
    const auto toward = [this](uint32_t low, uint32_t high) {
        const bool near = config_.anchors & low, far = config_.anchors & high;
        return near == far ? 0.0 : near ? -0.5 : 0.5;
    };
    const double x = toward(wayland::AnchorLeft, wayland::AnchorRight) * config_.size.width * (1 - kSmall);
    const double y = toward(wayland::AnchorTop, wayland::AnchorBottom) * config_.size.height * (1 - kSmall);
    return ipr::concat(ipr::Transform3D::scale(kSmall, kSmall), ipr::Transform3D::translation(x, y));
}

void PanelSurface::present() {
    ++generation_;
    deadline_.stop();
    host_->setAppearance(light_ ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
    if (entrance_ && !host_->isShown()) {
        View::performWithoutAnimation([this] {
            content_->setAlpha(0);
            content_->setTransform(away());
        });
    }
    presented_ = true;
    host_->surface().setLayerConfig(config_);
    host_->surface().setInputRegion(region_);
    host_->show();
    if (!entrance_) return;
    // Opened again while it goes, it turns around where it is
    const AnimationOptions onwards(AnimationCurve::EaseOut, 1, false, false, false, true);
    View::animate(entrance_->in, 0, onwards, [this] { content_->setAlpha(1); });
    View::animateSpring(entrance_->in, 0, 0, 0, onwards, [this] { content_->setTransform(ipr::Transform3D::identity); });
}

void PanelSurface::dismiss(std::function<void()> after) {
    if (after) after_.push_back(std::move(after));
    if (!presented_) {
        if (!host_->isShown() && !after_.empty()) afterTimer_.start(kFocusDelay);
        return;
    }
    presented_ = false;
    resignField();
    auto config = config_;
    config.keyboard = wayland::KeyboardInteractivity::None;
    host_->surface().setLayerConfig(config);
    host_->surface().setInputRegion(std::vector<wayland::Rect>{});
    const unsigned generation = ++generation_;
    if (!entrance_) { // after the event that closes it
        post([this, generation] {
            if (generation == generation_) finishHiding();
        });
        return;
    }
    deadline_.start(400ms);
    View::animate(
        entrance_->out, 0, AnimationOptions(AnimationCurve::EaseOut, 1, false, false, false, true),
        [this] {
            content_->setAlpha(0);
            content_->setTransform(away());
        },
        // Runs while a frame is being made, which is no time to take its surface away
        [this, generation, alive = std::weak_ptr(alive_)](bool) {
            const auto living = alive.lock();
            if (!living || !*living) return;
            post([this, generation] {
                if (generation == generation_) finishHiding();
            });
        }
    );
}

void PanelSurface::hideNow() {
    presented_ = false;
    resignField();
    ++generation_;
    finishHiding();
}

void PanelSurface::resignField() {
    // While the surface still has the keyboard. Hyprland takes a text input that only lost its focus for
    // enabled, and then does not wake the input method the next time: no Hangul from the second opening on.
    if (const auto responder = host_->contentWindow()->firstResponder()) responder->resignFirstResponder();
}

void PanelSurface::finishHiding() {
    deadline_.stop();
    if (presented_) return;
    host_->hide();
    if (onHidden) onHidden();
    ::malloc_trim(0);
    if (!after_.empty()) afterTimer_.start(kFocusDelay);
    else scheduleIdle();
}

void PanelSurface::scheduleIdle() {
    if (presented_ || !after_.empty() || !onIdle) return;
    const unsigned generation = generation_;
    post([this, generation] {
        if (generation == generation_ && !presented_ && after_.empty() && onIdle) {
            auto callback = onIdle;
            callback();
        }
    });
}

} // namespace os_shell::menus
