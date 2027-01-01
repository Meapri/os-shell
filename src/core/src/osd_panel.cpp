#include "os_shell/core/osd_panel.hpp"

#include <malloc.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace os_shell::core {
namespace {

using namespace std::chrono_literals;
using uiui::FontWeight;
using uiui::View;

// Symbol, line and number on one axis
constexpr double kMiddle = OsdPanel::kHeight / 2.0;
constexpr double kSymbol = 16, kSymbolCenter = 25;
constexpr double kLineStart = 44, kLineEnd = 176, kLineHeight = 34;
constexpr double kSide = 18, kValue = 32, kWord = 80, kGap = 8;
constexpr auto kLeave = 110ms;

uiui::AnimationOptions fade() { return {uiui::AnimationCurve::EaseOut, 1, false, false, false, true}; }

} // namespace

OsdPanel::OsdPanel(ShellContext &context)
    : context_(context), timer_(context.app.loop(), [this] {
          if (leaving_) setVisible(false);
          else dismiss();
      }), light_(context.isLight()) {}

OsdPanel::~OsdPanel() { shutdown(); }

void OsdPanel::ensureHost() {
    if (host_ || shutDown_) return;
    auto config = uiui::wayland::panels::osd({kWidth, kHeight});
    config.exclusiveZone = -1; // measured from the screen, not from what the bar reserves
    config.margins.bottom = bottomMargin({});
    host_ = uiui::LinuxHost::createPanel(context_.app, config, context_.makeBackend(), [this] {
        auto root = std::make_shared<View>();
        card_ = makeCompositorGlassCard(kMiddle);
        card_->setFrame({0, 0, kWidth, kHeight});
        root->addSubview(card_);
        const auto &content = card_->content();

        icon_ = makeSymbolView();
        content->addSubview(icon_);
        title_ = makeLabel(12.5, FontWeight::Medium);
        content->addSubview(title_);

        level_ = std::make_shared<uiui::Slider>();
        level_->setUserInteractionEnabled(false);
        level_->setSliderStyle(uiui::SliderStyle::Thumbless);
        level_->setMinimumTrackTintColor(ink(tone::part));
        level_->setMaximumTrackTintColor(rail(uiui::Color::withWhite(0, .1f)));
        content->addSubview(level_);

        readout_ = makeLabel(13.5, FontWeight::Semibold, tone::ink, uiui::TextAlignment::Right);
        readout_->setFrame({kWidth - kSide - kValue, kMiddle - 9, kValue, 18});
        content->addSubview(readout_);
        auto controller = std::make_shared<uiui::ViewController>();
        controller->setView(root);
        return controller;
    });
    host_->surface().setInputRegion(std::vector<uiui::wayland::Rect>{});
    host_->setAdaptiveAppearance(true);
    host_->setAppearance(light_ ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void OsdPanel::showOsd(const std::string &symbol, const std::string &label, double value, bool muted) {
    ensureHost();
    if (!host_) return;
    symbol_ = symbol;
    lastLabel_ = label;
    lastValue_ = value;
    lastMuted_ = muted;
    // Nothing is heard: the line is empty, whatever the volume is set to. The symbol tells it from 0.
    const double level = !muted && std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 0;
    const auto image = symbolImage(symbol, kSymbol);
    placeImage(*icon_, image, {kSymbolCenter, kMiddle});
    // The symbol says what is changing. Only one that does not exist needs the word.
    title_->setText(image ? "" : label);
    const double word = image ? 0 : std::min(std::ceil(title_->intrinsicContentSize().width), kWord);
    title_->setFrame({kSide, kMiddle - 9, word, 18});
    const double start = image ? kLineStart : kSide + word + kGap;
    level_->setFrame({start, kMiddle - kLineHeight / 2, kLineEnd - start, kLineHeight});
    level_->setValue(float(level), isVisible());
    readout_->setText(std::to_string(std::lround(level * 100)));
    reveal();
}

void OsdPanel::reveal() {
    auto config = host_->surface().layerConfig();
    const auto *monitor = focusedMonitor(context_.services.hypr);
    config.output = monitor ? monitor->name : "";
    if (const auto *system = context_.services.system) config.margins.bottom = bottomMargin(system->barPrefs());
    if (config != host_->surface().layerConfig()) host_->surface().setLayerConfig(config);

    timer_.stop();
    const bool wasHidden = !isVisible();
    if (wasHidden) {
        card_->setAlpha(0);
        host_->show();
    }
    if (wasHidden || leaving_) View::animate(.16, 0, fade(), [this] { card_->setAlpha(1); });
    leaving_ = false;
    if (duration_ > 0 && std::isfinite(duration_)) {
        timer_.start(std::chrono::duration_cast<uiui::wayland::Nanoseconds>(std::chrono::duration<double>(duration_)));
    }
}

void OsdPanel::dismiss() {
    if (!isVisible()) return;
    leaving_ = true;
    View::animate(std::chrono::duration<double>(kLeave).count(), 0, fade(), [this] { card_->setAlpha(0); });
    // Release the swapchain even if a display is no longer presenting frames.
    timer_.start(kLeave + 20ms);
}

void OsdPanel::setAppearance(bool light) {
    light_ = light;
    if (host_) host_->setAppearance(light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void OsdPanel::setVisible(bool visible) {
    if (visible) {
        ensureHost();
        if (!host_) return;
        return icon_->image() || !title_->text().empty() ? reveal() : showOsd(symbol_, lastLabel_, lastValue_, lastMuted_);
    }
    timer_.stop();
    leaving_ = false;
    if (!host_) return;
    retiredFrames_ += host_->surface().stats().presents;
    host_->hide();
    host_.reset();
    card_.reset();
    icon_.reset();
    title_.reset();
    readout_.reset();
    level_.reset();
    ::malloc_trim(0);
}

bool OsdPanel::isVisible() const { return host_ && host_->isShown(); }

void OsdPanel::shutdown() {
    shutDown_ = true;
    setVisible(false);
    host_.reset();
    card_.reset();
    icon_.reset();
    title_.reset();
    readout_.reset();
    level_.reset();
}

} // namespace os_shell::core
