#include "os_shell/core/osd_panel.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace os_shell::core {
namespace {

constexpr uiui::wayland::Size kSize{260, 56};
constexpr double kFadeIn = 0.16, kFadeOut = 0.18;

uiui::wayland::Nanoseconds seconds(double value) {
    return uiui::wayland::Nanoseconds(std::llround(value * 1e9));
}

void fade(const std::shared_ptr<uiui::View> &view, double duration, double alpha) {
    // From what is on screen: a key press during the fade-out turns it around without a jump
    const uiui::AnimationOptions options(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
    uiui::View::animate(duration, 0, options, [&] { view->setAlpha(alpha); });
}

} // namespace

OsdPanel::OsdPanel(ShellContext &context)
    : context_(context), timer_(context.app.loop(), [this] {
          if (!leaving_) return dismiss();
          leaving_ = false;
          if (host_) host_->hide(); // takes the swapchain with it
          if (icon_) icon_->setImage(nullptr);
      }) {
    host_ = uiui::LinuxHost::createPanel(context.app, uiui::wayland::panels::osd(kSize), context.makeBackend(), [this] {
        auto root = std::make_shared<uiui::View>();
        root->setUserInteractionEnabled(false);
        card_ = makeCompositorGlassCard(kSize.height / 2.0);
        card_->setFrame({0, 0, double(kSize.width), double(kSize.height)});
        root->addSubview(card_);

        const auto veil = makeTextVeil(kSize.height / 2.0);
        veil->setFrame({0, 0, double(kSize.width), double(kSize.height)});
        card_->contentView()->addSubview(veil);

        icon_ = std::make_shared<uiui::ImageView>();
        icon_->setContentGravity(ipr::ContentGravity::Center);
        icon_->setTintColor(ink(ShellPalette::inkPrimary));
        icon_->setUserInteractionEnabled(false);
        icon_->setFrame({16, 14, 28, 28});
        title_ = makeLabel(13, uiui::FontWeight::Semibold, ShellPalette::inkPrimary);
        title_->setFrame({54, 10, 100, 18});
        readout_ = makeLabel(13, uiui::FontWeight::Semibold, ShellPalette::inkPrimary, uiui::TextAlignment::Right);
        readout_->setFrame({158, 10, 80, 18});
        bar_ = std::make_shared<uiui::ProgressView>();
        bar_->setTrackTintColor(ink([](bool light) {
            return light ? uiui::Color(0, 0, 0, 0.16f) : uiui::Color(1, 1, 1, 0.22f);
        }));
        bar_->setFrame({54, 35, 184, 4});
        for (const auto &view : std::initializer_list<std::shared_ptr<uiui::View>>{icon_, title_, readout_, bar_}) {
            card_->contentView()->addSubview(view);
        }
        auto controller = std::make_shared<uiui::ViewController>();
        controller->setView(root);
        return controller;
    });
    // Clear glass: the veil in the card is what keeps its text readable over any window.
    applyPanelProfile(*host_, card_, uiui::wayland::GlassProfile::Clear);
    host_->surface().setInputRegion(std::vector<uiui::wayland::Rect>{});
    host_->setAppearance(context.uiStyle());
}

OsdPanel::~OsdPanel() {
    shutdown();
}

void OsdPanel::showOsd(const std::string &symbol, const std::string &label, double value, bool muted) {
    if (!host_) return;
    value = std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 0;
    if (symbol_ != symbol || !icon_->image()) {
        symbol_ = symbol;
        setSymbol(*icon_, symbol_, 19);
    }
    title_->setText(label);
    readout_->setText(muted ? "음소거" : std::to_string(int(std::lround(value * 100))) + "%");
    readout_->setTextColor(ink(muted ? ShellPalette::inkSecondary : ShellPalette::inkPrimary));
    bar_->setProgressTintColor(ink(muted ? ShellPalette::inkMuted : ShellPalette::accent));
    // Slides while it is on screen, and is simply there when it appears
    bar_->setProgress(float(value), host_->isShown() && !leaving_);
    reveal();
}

void OsdPanel::reveal() {
    leaving_ = false;
    if (icon_ && !icon_->image() && !symbol_.empty()) setSymbol(*icon_, symbol_, 19);
    if (!host_->isShown()) {
        if (const auto *monitor = focusedMonitor(context_.services.hypr)) {
            auto config = host_->surface().layerConfig();
            config.output = monitor->name;
            host_->surface().setLayerConfig(config);
        }
        uiui::View::performWithoutAnimation([this] { card_->setAlpha(0); });
        host_->show();
    }
    if (card_->alpha() < 1) fade(card_, kFadeIn, 1);
    if (duration_ > 0) timer_.start(seconds(duration_));
    else timer_.stop();
}

void OsdPanel::dismiss() {
    if (!host_ || !host_->isShown()) return;
    leaving_ = true;
    fade(card_, kFadeOut, 0);
    timer_.start(seconds(kFadeOut + 0.04));
}

void OsdPanel::setAppearance(bool lightMode) {
    if (host_) host_->setAppearance(lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void OsdPanel::setVisible(bool visible) {
    if (!host_) return;
    visible ? reveal() : dismiss();
}

bool OsdPanel::isVisible() const {
    return host_ && host_->isShown() && !leaving_;
}

void OsdPanel::shutdown() {
    timer_.stop();
    host_.reset();
}

} // namespace os_shell::core
