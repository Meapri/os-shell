#include "os_shell/menus/notifications_panel.hpp"

#include "kit.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include <algorithm>
#include <cmath>

namespace os_shell {

using namespace uiui;
using namespace menus;
using namespace std::chrono_literals;
namespace wl = uiui::wayland;
using os_services::Notification;

namespace {
constexpr wl::Size kSize{360, 420};
constexpr double kRadius = 18;
constexpr double kPadding = 14;
constexpr double kIcon = 36;
constexpr double kTextX = kPadding + kIcon + 12;
constexpr double kTextWidth = kSize.width - kTextX - kPadding;
constexpr double kSlide = 36;

// Unlike setFrame, also while the card is sliding in
void place(View &view, ipr::Rect frame) {
    view.setBounds({0, 0, frame.size.width, frame.size.height});
    view.setCenter({frame.origin.x + frame.size.width / 2, frame.origin.y + frame.size.height / 2});
}
} // namespace

struct NotificationsPanel::Impl {
    struct Toast {
        uint32_t id = 0;
        int64_t receivedMs = -1;
        double height = 0;
        std::shared_ptr<VisualEffectView> glass = makeGlass(kRadius);
        std::shared_ptr<Tile> tile = Tile::create(kRadius, {ink::clear(), ink::subtle(), ink::hover()});
        std::shared_ptr<IconView> icon = IconView::create();
        std::shared_ptr<Label> app = makeLabel(11.5, FontWeight::Medium, ink::muted());
        std::shared_ptr<Label> summary = makeLabel(14, FontWeight::Semibold, ink::primary());
        std::shared_ptr<Label> body = makeLabel(12.5, FontWeight::Regular, ink::secondary());
        std::shared_ptr<Tile> close = Tile::button("xmark", 11, 26);
    };

    ShellContext &context;
    std::unique_ptr<PanelSurface> surface;
    Connections connections;
    std::optional<bool> appearanceOverride;
    std::vector<std::shared_ptr<Toast>> toasts; // on screen, newest first
    std::vector<std::shared_ptr<Toast>> leaving;
    // Ends the last fade when the compositor sends no frames
    std::unique_ptr<wl::Timer> deadline;
    std::shared_ptr<View> root;
    uint32_t hovered = 0;
    int rightInset = 0;
    bool allowed = true;

    explicit Impl(ShellContext &shell) : context(shell) {
        if (auto *system = context.services.system)
            connections.on(system->prefsChanged, [this] {
                if (surface) arrange();
            }); // the bar may have moved
        if (auto *notifications = context.services.notifications) {
            connections.on(notifications->changed, [this] { sync(); });
            if (!notifications->toasts().empty()) sync();
        }
    }

    ~Impl() { setHovered(0); }

    void ensureSurface() {
        if (surface) return;
        surface = std::make_unique<PanelSurface>(context, wl::panels::notifications(kSize), [&](View &view) {
            root = std::make_shared<View>();
            root->setFrame({0, 0, double(kSize.width), double(kSize.height)});
            view.addSubview(root);
        }, false);
        surface->setInputRegion(std::vector<wl::Rect>{});
        // Its output is gone. The toasts go on to the one that is left.
        surface->onClosed = [this] { surface->post([this] { restart(); }); };
        deadline = std::make_unique<wl::Timer>(context.app.loop(), [this] {
            for (const auto &toast : std::exchange(leaving, {})) toast->glass->removeFromSuperview();
            hideIfEmpty();
        });
        if (appearanceOverride) surface->setAppearance(*appearanceOverride);
        arrange();
    }

    void sync() {
        auto *service = context.services.notifications;
        const auto &wanted = service->toasts();
        const size_t count = allowed ? wanted.size() : 0;
        if (!surface && count == 0) return;
        if (count > 0) ensureSurface();
        const auto isWanted = [&](uint32_t id) {
            return count > 0 && std::ranges::find(wanted, id, &Notification::id) != wanted.end();
        };
        for (const auto &toast : toasts)
            if (!isWanted(toast->id)) leave(toast);
        std::erase_if(toasts, [&](const auto &toast) { return !isWanted(toast->id); });
        if (count == 0) {
            surface->setInputRegion(std::vector<wl::Rect>{});
            hideIfEmpty();
            return;
        }
        std::vector<std::shared_ptr<Toast>> next;
        std::vector<double> heights;
        for (const Notification &notification : wanted) {
            const auto known = std::ranges::find(toasts, notification.id, &Toast::id);
            auto toast = known == toasts.end() ? makeToast(notification.id) : *known;
            show(*toast, notification);
            heights.push_back(toast->height);
            next.push_back(std::move(toast));
        }
        const auto rects = toastRects(heights, kSize.width, kSize.height);
        for (size_t i = 0; i < next.size(); ++i) {
            const bool isNew = std::ranges::find(toasts, next[i]) == toasts.end();
            // One that does not fit waits below until there is room
            const bool fits = i < rects.size();
            const ipr::Rect frame{0, fits ? rects[i].y : kSize.height, double(kSize.width), next[i]->height};
            if (isNew) enter(*next[i], frame);
            else if (next[i]->glass->center().y != frame.origin.y + frame.size.height / 2)
                View::animateSpring(0.3, 0, 0, 0, {}, [&] { place(*next[i]->glass, frame); });
        }
        toasts = std::move(next);
        surface->setInputRegion(rects);
        present();
    }

    void present() {
        if (surface->isPresented()) return;
        arrange();
        surface->present();
    }

    void arrange() {
        auto config = wl::panels::notifications(kSize);
        if (auto *system = context.services.system) config = clearOfBar(config, system->barPrefs());
        config.margins.right += rightInset;
        if (config == surface->config()) return;
        surface->setConfig(config);
        if (surface->isPresented()) surface->host().surface().setLayerConfig(config);
    }

    std::shared_ptr<Toast> makeToast(uint32_t id) {
        auto toast = std::make_shared<Toast>();
        toast->id = id;
        View &card = *toast->glass->contentView();
        // Regular glass holds a card this small back less than a menu: it takes more of the same veil.
        static const Color veil = Color::dynamic([](const TraitCollection &traits) {
            return traits.userInterfaceStyle != UserInterfaceStyle::Dark ? Color(1, 1, 1, 0.02f) : Color(0.04f, 0.04f, 0.05f, 0.20f);
        });
        card.setBackgroundColor(veil);
        card.addSubview(toast->tile);
        for (const auto &view : std::initializer_list<std::shared_ptr<View>>{
                 toast->icon, toast->app, toast->summary, toast->body, toast->close})
            toast->tile->addSubview(view);
        toast->icon->setFrame({kPadding, kPadding, kIcon, kIcon});
        toast->close->setSymbol("xmark", 11, ink::secondary());
        toast->close->setFrame({kSize.width - 26 - 8.0, 8, 26, 26});
        toast->body->setNumberOfLines(2);
        toast->tile->onHover = [this, id](std::optional<ipr::Point> point) {
            if (point) setHovered(id);
            else if (hovered == id) setHovered(0);
        };
        toast->close->onClick = [this, id](bool) { context.services.notifications->dismissToast(id); };
        toast->tile->onClick = [this, id](bool secondary) {
            auto *service = context.services.notifications;
            const auto found = std::ranges::find(service->toasts(), id, &Notification::id);
            if (found == service->toasts().end()) return;
            if (!secondary && found->hasDefaultAction) service->invokeAction(id);
            // A resident notification stays in the inbox after its action
            service->dismissToast(id);
        };
        // Like a panel at its edge: the compositor's glass for each
        surface->host().setGlassProfile(toast->glass, wl::GlassProfile::Regular);
        return toast;
    }

    void show(Toast &toast, const Notification &notification) {
        if (toast.receivedMs == notification.receivedMs && toast.summary->text() == oneLine(notification.summary)
            && toast.body->text() == oneLine(notification.body))
            return;
        toast.receivedMs = notification.receivedMs;
        const std::string app = notification.appName.empty() ? "알림" : notification.appName;
        toast.app->setText(app + " · " + ago(notification.receivedMs, wallClockMs()));
        toast.summary->setText(oneLine(notification.summary));
        toast.body->setText(oneLine(notification.body));
        std::shared_ptr<const Image> image;
        if (auto *apps = context.services.apps) {
            const double scale = surface->displayScale();
            const auto icon =
                os_services::NotificationService::icon(notification, int(std::lround(kIcon * scale)), apps->icons());
            image = icon ? imageFromRgba(*icon, scale) : nullptr;
        }
        toast.icon->show(std::move(image), app);

        double y = kPadding;
        toast.app->setFrame({kTextX, y, kTextWidth - 24, 15});
        y += 17;
        toast.summary->setHidden(toast.summary->text().empty());
        if (!toast.summary->text().empty()) {
            toast.summary->setFrame({kTextX, y, kTextWidth, 19});
            y += 20;
        }
        toast.body->setHidden(toast.body->text().empty());
        if (!toast.body->text().empty()) {
            const double height = std::ceil(toast.body->sizeThatFits({kTextWidth, 60}).height);
            toast.body->setFrame({kTextX, y + 1, kTextWidth, height});
            y += height + 1;
        }
        toast.height = std::max(y, kPadding + kIcon) + kPadding;
        toast.tile->setFrame({0, 0, double(kSize.width), toast.height});
    }

    void enter(Toast &toast, ipr::Rect frame) {
        View::performWithoutAnimation([&] {
            toast.glass->setFrame(frame);
            toast.glass->setAlpha(0);
            toast.glass->setTransform(ipr::Transform3D::translation(kSlide, 0));
            root->addSubview(toast.glass);
        });
        View::animate(0.2, 0, {AnimationCurve::EaseOut}, [&] { toast.glass->setAlpha(1); });
        View::animateSpring(0.36, 0, 0, 0, {}, [&] { toast.glass->setTransform(ipr::Transform3D::identity); });
    }

    void leave(const std::shared_ptr<Toast> &toast) {
        // No event says that the pointer left something that is gone, and a hovered toast stops the clock
        if (hovered == toast->id) setHovered(0);
        toast->glass->setUserInteractionEnabled(false);
        leaving.push_back(toast);
        deadline->start(500ms);
        View::animate(
            0.18, 0, {AnimationCurve::EaseIn},
            [&] {
                toast->glass->setAlpha(0);
                toast->glass->setTransform(ipr::Transform3D::translation(kSlide, 0));
            },
            [this, weak = std::weak_ptr(toast)](bool) {
                // Runs while a frame is being made. An expired toast means that this is gone as well.
                if (weak.expired()) return;
                surface->post([this, weak] {
                    if (const auto gone = weak.lock()) {
                        gone->glass->removeFromSuperview();
                        std::erase(leaving, gone);
                    }
                    hideIfEmpty();
                });
            }
        );
    }

    void hideIfEmpty() {
        if (!leaving.empty()) return;
        deadline->stop();
        if (toasts.empty() && surface->isPresented()) surface->hideNow();
    }

    void restart() {
        for (const auto &list : {toasts, leaving})
            for (const auto &toast : list) toast->glass->removeFromSuperview();
        toasts.clear();
        leaving.clear();
        setHovered(0);
        sync();
    }

    void setHovered(uint32_t id) {
        if (hovered == id) return;
        hovered = id;
        if (auto *service = context.services.notifications) service->setHovered(id != 0);
    }

    void setRightInset(int points) {
        if (rightInset == points) return;
        rightInset = points;
        if (surface) arrange();
    }
};

NotificationsPanel::NotificationsPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
NotificationsPanel::~NotificationsPanel() = default;

void NotificationsPanel::setRightInset(int points) {
    if (impl_) impl_->setRightInset(points);
}
void NotificationsPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->appearanceOverride = lightMode;
    if (impl_->surface) impl_->surface->setAppearance(lightMode);
}
void NotificationsPanel::setVisible(bool visible) {
    if (!impl_ || impl_->allowed == visible) return;
    impl_->allowed = visible;
    if (impl_->context.services.notifications) impl_->sync();
}
bool NotificationsPanel::isVisible() const { return impl_ && impl_->surface && impl_->surface->isPresented() && !impl_->toasts.empty(); }
void NotificationsPanel::shutdown() { impl_.reset(); }
LinuxHost *NotificationsPanel::host() const { return impl_ && impl_->surface ? &impl_->surface->host() : nullptr; }

} // namespace os_shell
