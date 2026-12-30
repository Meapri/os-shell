#include "panel_surface.hpp"

#include "widgets.hpp"

#include "UiUi/Controllers/ViewController.h"

#include "os_services/paths.hpp"

#include <sys/epoll.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <cstdlib>

namespace os_shell::agent {

using namespace uiui;

namespace {
constexpr double kFadeIn = 0.20;
constexpr double kFadeOut = 0.14;
constexpr int kMostWaits = 100;
constexpr double kRestScale = 0.97;
constexpr size_t kPasteBytes = 4000;

AnimationOptions easeOut() {
    return {AnimationCurve::EaseOut, 1, false, false, false, true};
}
} // namespace

std::shared_ptr<LinuxTextField> makePromptField() {
    auto field = std::make_shared<LinuxTextField>();
    // The field has no setting for it, and only holds its labels once it was laid out.
    field->setNeedsLayout();
    field->layoutIfNeeded();
    const std::function<void(View &)> visit = [&](View &view) {
        if (auto *label = dynamic_cast<Label *>(&view); label && label->textColor() == Color::placeholderText()) {
            label->setTextColor(ink::muted());
        }
        for (const auto &child : view.subviews()) {
            visit(*child);
        }
    };
    visit(*field);
    return field;
}

struct PanelSurface::ClipboardRunner {
    os_services::Reactor reactor;
    os_services::ProcessRunner processes{reactor};
    std::unique_ptr<wayland::EventLoop::Watch> watch;
    explicit ClipboardRunner(wayland::EventLoop &loop)
        : watch(loop.watch(reactor.fd(), EPOLLIN, [this](uint32_t) { reactor.dispatch(); })) {}
};

PanelSurface::PanelSurface(ShellContext &context, wayland::LayerConfig config)
    : context_(context), config_(std::move(config)), light_(context.isLight()),
      sheetHeight_(config_.size.height) {
    config_.keyboard = wayland::KeyboardInteractivity::Exclusive;
}

PanelSurface::~PanelSurface() {
    onHidden = {};
    close(false);
}

bool PanelSurface::isOnScreen() const {
    return host_ && host_->isShown();
}

void PanelSurface::create() {
    closing_ = std::make_unique<wayland::Timer>(context_.app.loop(), [this] { finishClosing(); });
    opening_ = std::make_unique<wayland::Timer>(context_.app.loop(), [this] { fadeIn(); });
    host_ = LinuxHost::createPanel(context_.app, config_, context_.makeBackend(), [this] {
        const double width = config_.size.width;
        auto root = std::make_shared<View>();
        sheet_ = std::make_shared<View>();
        sheet_->setFrame({0, 0, width, sheetHeight_});
        glass_ = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(GlassEffectStyle::Regular));
        glass_->setContinuousCornerRadius(kCornerRadius);
        glass_->setFrame({0, 0, width, sheetHeight_});
        glass_->setUserInteractionEnabled(false);
        // The veil the menus have (src/menus/src/kit.cpp): muted ink fades on dark glass over a white window.
        const auto &veil = glass_->contentView();
        veil->setBackgroundColor(ink::veil());
        veil->layer()->setCornerRadius(kCornerRadius);
        veil->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
        // Beside the glass and not in it: glass turns the text inside it vibrant.
        content_ = std::make_shared<View>();
        content_->setFrame({0, 0, width, sheetHeight_});
        content_->setClipsToBounds(true);
        sheet_->addSubview(glass_);
        sheet_->addSubview(content_);
        root->addSubview(sheet_);
        auto controller = std::make_shared<ViewController>();
        controller->setView(root);
        return controller;
    });
    host_->setGlassProfile(glass_, wayland::GlassProfile::Regular);
    host_->setAppearance(light_ ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
    host_->setKeyHandler([this](const wayland::KeyInput &key) {
        if (!key.pressed) {
            return false;
        }
        if (key.keysym == XKB_KEY_Escape) {
            if (!key.repeats && onEscape) {
                onEscape();
            }
            return true;
        }
        return onKey && onKey(key);
    });
    // Its output is gone. Not from inside the callback: closing hides the surface.
    host_->setClosedHandler([this] { closing_->start(std::chrono::nanoseconds(1)); });
    if (build) {
        build();
    }
}

void PanelSurface::open() {
    if (closing_) {
        closing_->stop();
    }
    if (!host_) {
        create();
    }
    const bool fresh = !host_->isShown();
    open_ = true;
    auto config = host_->surface().layerConfig();
    config.keyboard = wayland::KeyboardInteractivity::Exclusive;
    host_->surface().setLayerConfig(config);
    if (fresh) {
        View::performWithoutAnimation([this] {
            sheet_->setAlpha(0);
            sheet_->setTransform(ipr::Transform3D::scale(kRestScale, kRestScale, 1));
        });
        applyInputRegion();
        presentsBefore_ = host_->surface().stats().presents;
        waits_ = 0;
        host_->show();
    }
    fadeIn();
}

void PanelSurface::fadeIn() {
    if (!open_) {
        return;
    }
    // Not before the first frame is out: the renderer may take longer to start than the fade lasts. An output
    // that is off never shows one.
    if (host_->surface().stats().presents == presentsBefore_ && ++waits_ < kMostWaits) {
        opening_->start(std::chrono::milliseconds(4));
        return;
    }
    View::animate(kFadeIn, 0, easeOut(), [this] {
        sheet_->setAlpha(1);
        sheet_->setTransform({});
    });
}

void PanelSurface::close(bool animated) {
    if (opening_) {
        opening_->stop();
    }
    if (!isOnScreen()) {
        open_ = false;
        return;
    }
    if (!animated) {
        finishClosing();
        return;
    }
    if (!open_) {
        return;
    }
    open_ = false;
    // Now, so that the fade swallows neither keys nor clicks.
    auto config = host_->surface().layerConfig();
    config.keyboard = wayland::KeyboardInteractivity::None;
    host_->surface().setLayerConfig(config);
    host_->surface().setInputRegion(std::vector<wayland::Rect>{});
    View::animate(kFadeOut, 0, easeOut(), [this] {
        sheet_->setAlpha(0);
        sheet_->setTransform(ipr::Transform3D::scale(kRestScale, kRestScale, 1));
    });
    closing_->start(std::chrono::milliseconds(int(kFadeOut * 1000) + 30));
}

void PanelSurface::finishClosing() {
    if (closing_) {
        closing_->stop();
    }
    open_ = false;
    if (host_) {
        host_->hide();
    }
    if (onHidden) {
        onHidden();
    }
}

void PanelSurface::setAppearance(bool light) {
    light_ = light;
    if (host_) {
        host_->setAppearance(light ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
    }
}

void PanelSurface::setSheetHeight(double height, bool animated) {
    if (height == sheetHeight_) {
        return;
    }
    sheetHeight_ = height;
    if (!host_) {
        return;
    }
    const auto change = [this] {
        const ipr::Rect frame{0, 0, double(config_.size.width), sheetHeight_};
        // The top edge stays: the scale of an opening sheet is about its middle.
        sheet_->setBounds(frame);
        sheet_->setCenter({frame.size.width / 2, frame.size.height / 2});
        glass_->setFrame(frame);
        content_->setFrame(frame);
    };
    if (animated && isOnScreen()) {
        View::animateSpring(0.42, 0, 0, 0, easeOut(), change);
    } else {
        View::performWithoutAnimation(change);
    }
    if (open_) {
        applyInputRegion();
    }
}

void PanelSurface::applyInputRegion() {
    host_->surface().setInputRegion(
        std::vector<wayland::Rect>{{0, 0, double(config_.size.width), sheetHeight_}}
    );
}

void PanelSurface::resetComposition(LinuxTextField &field) {
    field.endComposition();
    if (!host_ || !field.isFirstResponder()) {
        return;
    }
    // The input method starts over when the text it edits goes away and comes back.
    field.resignFirstResponder();
    host_->textInputStateDidChange();
    field.becomeFirstResponder();
    host_->textInputStateDidChange();
}

// ---- Clipboard ----

PanelSurface::ClipboardRunner &PanelSurface::ensureClipboard() {
    if (!clipboard_) {
        clipboard_ = std::make_unique<ClipboardRunner>(context_.app.loop());
    }
    return *clipboard_;
}

void PanelSurface::copy(const std::string &text) {
    // Through a private file: an argument would show in the process list, and is limited to 128 KiB.
    std::string path = os_services::paths::runtimeDir() + "/os-agent-copy-XXXXXX";
    const int file = mkstemp(path.data());
    if (file < 0) {
        return;
    }
    size_t written = 0;
    while (written < text.size()) {
        const ssize_t count = write(file, text.data() + written, text.size() - written);
        if (count <= 0) {
            break;
        }
        written += size_t(count);
    }
    ::close(file);
    ensureClipboard().processes.detach(
        {"sh", "-c", "wl-copy --type 'text/plain;charset=utf-8' < \"$1\"; rm -f \"$1\"", "sh", path}
    );
}

void PanelSurface::pasteInto(const std::shared_ptr<LinuxTextField> &field) {
    ensureClipboard().processes.run(
        {"wl-paste", "--no-newline", "--type", "text"},
        [this, weak = std::weak_ptr(field)](const os_services::ProcessResult &result) {
            const auto target = weak.lock();
            if (!target || !open_ || !result.ok() || result.out.empty()) {
                return;
            }
            // One line, and no longer than a field can show; the clipboard toggle shares the rest.
            std::string text = result.out.substr(0, kPasteBytes);
            while (text.size() < result.out.size() && !text.empty() && (text.back() & 0x80)) {
                const bool lead = (static_cast<unsigned char>(text.back()) & 0xC0) == 0xC0;
                text.pop_back();
                if (lead) {
                    break;
                }
            }
            std::ranges::replace_if(text, [](char c) { return c == '\n' || c == '\r' || c == '\t'; }, ' ');
            target->endComposition();
            target->commitText(text);
            host_->textInputStateDidChange();
        }
    );
}

} // namespace os_shell::agent
