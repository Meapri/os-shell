#include "os_shell/core/osd_panel.hpp"

#include "Scene/Layer.h"
#include "UiUi/Animation/Spring.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace os_shell::core {

uiui::Color support(bool light); // ui_helpers.cpp

namespace {

using namespace std::chrono_literals;
using uiui::FontWeight;
using uiui::View;

// Symbol, line and number on one axis: 20 | 24 | 52 ... 208 | 220 ... 268. The card is 288 wide, more only when a
// word has to stand in for the symbol. The surface has room for the widest one; nothing of it takes a click.
constexpr int kHeight = 52, kMaxWidth = 360, kFromWorkArea = 24;
constexpr double kWidth = 288, kMiddle = kHeight / 2.0;
constexpr double kInset = 20, kSymbolBox = 32, kLine = 156, kGap = 12, kValue = 48;
constexpr double kSymbol = 18;
constexpr auto kLeave = 110ms;

// The native line, on a spring that keeps its speed when the next key press comes before it has settled. What is
// filled is a stroke like any other here: one physical pixel of the opposite tone runs around it.
class LevelLine final : public uiui::ProgressView {
public:
    LevelLine() {
        ground_->setCornerCurve(ipr::CornerCurve::Circular);
        layer()->insertSublayer(ground_, 0);
    }

    void moveTo(double level, bool animated) {
        target_ = level;
        if (!animated) {
            position_ = level;
            velocity_ = 0;
            setProgress(float(level));
            return setNeedsLayout();
        }
        if (position_ != target_) setNeedsAnimationUpdate();
    }

protected:
    bool advanceAnimations(double timestamp) override {
        const double elapsed = last_ > 0 ? std::clamp(timestamp - last_, 0.0, 1.0 / 30) : 1.0 / 60;
        spring_.update(position_, velocity_, target_, elapsed);
        const bool settled = std::abs(position_ - target_) < .002 && std::abs(velocity_) < .02;
        if (settled) {
            position_ = target_;
            velocity_ = 0;
        }
        last_ = settled ? 0 : timestamp;
        setProgress(float(position_));
        return !settled;
    }

    // After every step: setProgress asks for a layout
    void layoutSubviews() override {
        ProgressView::layoutSubviews();
        const auto &traits = traitCollection();
        const double pixel = 1 / (traits.displayScale > 0 ? traits.displayScale : 1);
        const auto [width, height] = bounds().size;
        const double filled = std::max(std::round(width * std::clamp(position_, 0.0, 1.0)), 2 * height); // as UiUi fills it
        ground_->setCompositesInParent(position_ > 0);
        ground_->setFrame({-pixel, -pixel, filled + pixel * 2, height + pixel * 2});
        ground_->setCornerRadius(height / 2 + pixel);
        ground_->setBackgroundColor(ink(support).components(traits));
    }

private:
    const std::shared_ptr<ipr::Layer> ground_ = std::make_shared<ipr::Layer>();
    const uiui::Spring spring_ = uiui::Spring::fromSettlingDuration(.16, 1);
    double position_ = 0, velocity_ = 0, target_ = 0, last_ = 0;
};

// Pretendard's figures differ in width. Each gets the widest one's advance, so that neither the ones nor the
// percent sign moves from 9 to 10 to 100. It stays one string.
uiui::AttributedString percent(int value, const uiui::Font &font) {
    static const auto widths = [&font] {
        std::array<double, 10> out{};
        for (size_t i = 0; i < out.size(); ++i) {
            uiui::TextAttributes attributes;
            attributes.font = font;
            if (const auto digit = uiui::StringLayout::create({std::to_string(i), attributes}, {})) out[i] = digit->size().width;
        }
        return out;
    }();
    const double widest = std::ranges::max(widths);
    const auto side = [&](char c) { return c == '%' ? 0 : (widest - widths[size_t(c - '0')]) / 2; };
    const auto text = std::to_string(value) + "%";
    uiui::AttributedString out;
    for (size_t i = 0; i < text.size(); ++i) {
        uiui::TextAttributes attributes;
        attributes.kern = side(text[i]) + (i + 1 < text.size() ? side(text[i + 1]) : 0);
        out.append(text.substr(i, 1), attributes);
    }
    return out;
}

uiui::AnimationOptions fade() { return {uiui::AnimationCurve::EaseOut, 1, false, false, false, true}; }

} // namespace

OsdPanel::OsdPanel(ShellContext &context)
    : context_(context), timer_(context.app.loop(), [this] {
          if (leaving_) setVisible(false);
          else dismiss();
      }) {
    auto config = uiui::wayland::panels::osd({kMaxWidth, kHeight});
    config.margins.bottom = kFromWorkArea;
    host_ = uiui::LinuxHost::createPanel(context.app, config, context.makeBackend(), [this] {
        auto root = std::make_shared<View>();
        card_ = makeCompositorGlassCard(kMiddle, uiui::GlassEffectStyle::Clear);
        root->addSubview(card_);
        const auto &content = card_->contentView();

        icon_ = makeSymbolView(symbol_, kSymbol, ShellPalette::inkPrimary);
        icon_->setContentGravity(ipr::ContentGravity::Left); // the speaker stays while its waves change
        content->addSubview(icon_);
        title_ = makeLabel(14, FontWeight::Medium, ShellPalette::inkPrimary);
        content->addSubview(title_);

        bar_ = std::make_shared<LevelLine>();
        bar_->setTrackTintColor(ink(ShellPalette::inkPrimary).withAlphaComponent(.21f));
        bar_->setProgressTintColor(ink(ShellPalette::inkPrimary));
        content->addSubview(bar_);

        readout_ = makeLabel(14, FontWeight::Semibold, ShellPalette::inkPrimary, uiui::TextAlignment::Right);
        content->addSubview(readout_);
        auto controller = std::make_shared<uiui::ViewController>();
        controller->setView(root);
        return controller;
    });
    host_->surface().setInputRegion(std::vector<uiui::wayland::Rect>{});
    applyPanelProfile(*host_, card_, uiui::wayland::GlassProfile::Clear);
    setAppearance(context.isLight());
}

OsdPanel::~OsdPanel() { shutdown(); }

void OsdPanel::showOsd(const std::string &symbol, const std::string &label, double value, bool muted) {
    if (!host_) return;
    const auto level = std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : 0.0;
    if (symbol != symbol_ || !icon_->image()) {
        symbol_ = symbol;
        setSymbol(*icon_, symbol_, kSymbol);
    }
    // The symbol says what is changing. Only one that does not exist needs the word.
    title_->setText(icon_->image() ? "" : label);
    const double word = title_->text().empty() ? 0 : std::ceil(title_->intrinsicContentSize().width);
    const double before = word > 0 ? std::min(word, kMaxWidth - kWidth + kSymbolBox - kGap) + kGap : kSymbolBox;
    const double width = kWidth - kSymbolBox + before;
    card_->setFrame({std::round((kMaxWidth - width) / 2), 0, width, kHeight});
    icon_->setFrame({kInset, kMiddle - 12, kSymbolBox, 24});
    title_->setFrame({kInset, kMiddle - 10, before - kGap, 20});
    bar_->setFrame({kInset + before, kMiddle - 2, kLine, 4});
    readout_->setFrame({width - kInset - kValue, kMiddle - 10, kValue, 20});

    if (muted) readout_->setText("음소거");
    else readout_->setAttributedText(percent(int(std::lround(level * 100)), readout_->font()));
    // Nothing is heard: the line is empty, and the word tells it from 0%
    std::static_pointer_cast<LevelLine>(bar_)->moveTo(muted ? 0 : level, isVisible());
    reveal();
}

void OsdPanel::reveal() {
    auto config = host_->surface().layerConfig();
    const auto *monitor = focusedMonitor(context_.services.hypr);
    config.output = monitor ? monitor->name : "";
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
    if (host_) host_->setAppearance(light ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark);
}

void OsdPanel::setVisible(bool visible) {
    if (!host_) return;
    if (visible) return card_->bounds().size.width > 0 ? reveal() : showOsd(symbol_, "음량", 0, false);
    timer_.stop();
    leaving_ = false;
    host_->hide();
}

bool OsdPanel::isVisible() const { return host_ && host_->isShown(); }

void OsdPanel::shutdown() {
    setVisible(false);
    host_.reset();
}

} // namespace os_shell::core
