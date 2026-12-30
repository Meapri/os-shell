#include "panel_surface.hpp"

#include "UiUi/Events/EventDispatcher.h"

namespace os_shell::menus {

using namespace uiui;
using namespace std::chrono_literals;

namespace {
constexpr double kFadeIn = 0.16;
constexpr double kFadeOut = 0.14;
constexpr double kSmall = 0.965;
// The compositor gives the focus back when the layer is gone; a focus request has to come later.
constexpr auto kFocusDelay = 30ms;
} // namespace

PanelSurface::PanelSurface(
    ShellContext &context, wayland::LayerConfig config, const std::function<void(View &)> &build, bool fades
)
    : context_(context), config_(std::move(config)), deadline_(context.app.loop(), [this] { finishHiding(); }),
      afterTimer_(context.app.loop(), [this] {
          for (const auto &task : std::exchange(after_, {})) task();
      }),
      light_(context.isLight()), fades_(fades) {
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
    // UiUi drops every hover of a scene that does not draw the pointer itself, and LinuxHost leaves that to the
    // compositor. With a locked pointer it draws none, and still tells recognizers that ask for it (Tile's).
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

void PanelSurface::present() {
    ++generation_;
    deadline_.stop();
    host_->setAppearance(light_ ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
    if (fades_ && !host_->isShown()) {
        View::performWithoutAnimation([this] {
            content_->setAlpha(0);
            content_->setTransform(ipr::Transform3D::scale(kSmall, kSmall));
        });
    }
    presented_ = true;
    host_->surface().setLayerConfig(config_);
    host_->surface().setInputRegion(region_);
    host_->show();
    if (!fades_) return;
    View::animate(kFadeIn, 0, {AnimationCurve::EaseOut}, [this] { content_->setAlpha(1); });
    View::animateSpring(0.3, 0.12, 0, 0, {}, [this] {
        content_->setTransform(ipr::Transform3D::identity);
    });
}

void PanelSurface::dismiss(std::function<void()> after) {
    if (after) after_.push_back(std::move(after));
    if (!presented_) {
        if (!host_->isShown() && !after_.empty()) afterTimer_.start(kFocusDelay);
        return;
    }
    if (!fades_) {
        hideNow();
        return;
    }
    presented_ = false;
    resignField();
    auto config = config_;
    config.keyboard = wayland::KeyboardInteractivity::None;
    host_->surface().setLayerConfig(config);
    host_->surface().setInputRegion(std::vector<wayland::Rect>{});
    const unsigned generation = ++generation_;
    deadline_.start(400ms);
    View::animate(
        kFadeOut, 0, {AnimationCurve::EaseOut},
        [this] {
            content_->setAlpha(0);
            content_->setTransform(ipr::Transform3D::scale(kSmall, kSmall));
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
    if (!after_.empty()) afterTimer_.start(kFocusDelay);
}

} // namespace os_shell::menus
