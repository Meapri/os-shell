#include "panel_surface.hpp"
#include "os_shell/glass.hpp"

#include <malloc.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>

namespace os_shell::agent {
using namespace uiui;
using namespace std::chrono_literals;
using os_services::AgentTask;

namespace {
constexpr int margin = 12; // for what the glass bends outside of its edge
constexpr double kEnter = .18, kLeave = .12;
constexpr double kTravel = 8; // what is on the glass comes up by; the glass itself stays put
const std::string kCopied = "복사했습니다";
} // namespace

// No clipboard daemon of our own. wl-copy takes ownership of a complete
// answer, including fenced blocks and newlines, asynchronously on its stdin.
struct PanelSurface::Clipboard {
    os_services::Reactor reactor;
    os_services::ProcessRunner runner{reactor};
    std::unique_ptr<wayland::EventLoop::Watch> watch;

    explicit Clipboard(wayland::EventLoop &loop) {
        watch = loop.watch(reactor.fd(), EPOLLIN, [this](uint32_t) { reactor.dispatch(); });
    }
};

PanelSurface::PanelSurface(ShellContext &context)
    : ctx(context), service(context.services.agent), light_(context.isLight()) {}

PanelSurface::~PanelSurface() { shutdown(); }

wayland::Size PanelSurface::outputSize() const {
    if (const auto *hypr = ctx.services.hypr) {
        for (const auto &monitor : hypr->monitors()) {
            if (!monitor.focused || monitor.scale <= 0) continue;
            wayland::Size size{int(monitor.width / monitor.scale), int(monitor.height / monitor.scale)};
            if (monitor.transform % 2) std::swap(size.width, size.height);
            return size;
        }
    }
    return {1280, 800};
}

bool PanelSurface::prepare(wayland::LayerConfig config, std::optional<int> left) {
    if (!life_) return false;
    // Leave space for the outer refraction. Only the glass itself takes input.
    config.anchors = wayland::AnchorBottom | (left ? wayland::AnchorLeft : 0u);
    config.margins = {0, 0, kAboveBar - margin, left ? *left - margin : 0};
    config.exclusiveZone = -1; // measured from the edge of the screen, not from the bar
    config.keyboard = wayland::KeyboardInteractivity::Exclusive;
    const auto size = config.size;
    config.size.width += margin * 2;
    config.size.height += margin * 2;
    if (host_ && host_->isShown()) return true;
    width = size.width;
    maxHeight = size.height;
    if (host_) {
        // The screen may have changed since.
        if (config != host_->surface().layerConfig()) host_->surface().setLayerConfig(config);
        return true;
    }
    host_ = LinuxHost::createPanel(ctx.app, config, ctx.makeBackend(), [this] {
        root = std::make_shared<ViewController>();
        auto canvas = std::make_shared<View>();
        root->setView(canvas);
        glass_ = makeShellGlass(kRadius);
        glass_->setFrame({margin, margin, width, maxHeight});
        canvas->addSubview(glass_);
        sheet = place(glass_->contentView(), std::make_shared<View>(), {0, 0, width, maxHeight});
        // The backdrop is the compositor's: uiui's own vibrancy would have nothing to sample.
        TraitCollection plain;
        plain.vibrancy = UserInterfaceVibrancy::None;
        plain.userInterfaceRenderingMode = UserInterfaceRenderingMode::Standard;
        sheet->setTraitOverrides(plain);
        sheet->setTintColor(ink::primary());
        field = makeField();
        field->setOnSubmit([this](LinuxTextField &) {
            if (visible_ && !asking && (!task() || !task()->running())) submit();
        });
        spinner = makeSpinner();
        send = makeButton(ButtonConfiguration::Style::Filled, {}, "arrow.up", kComposer, [this] {
            if (task() && task()->running()) cancelTask();
            else if (!asking) submit();
        });
        noticeIcon_ = makeIcon("info.circle", 12);
        noticeText_ = makeLabel(font(11.5));
        for (const ViewPtr &part : {ViewPtr(field), ViewPtr(send), ViewPtr(noticeIcon_), ViewPtr(noticeText_)})
            sheet->addSubview(part);
        build();
        return root;
    });
    host_->setGlassProfile(glass_, kGlassProfile);
    host_->setAppearance(light_ ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
    host_->setAdaptiveAppearance(true);
    host_->setKeyHandler([this](const auto &event) { return handleKey(event); });
    host_->setClosedHandler([this] { suspend(); });
    if (!closeTimer_) closeTimer_ = std::make_unique<wayland::Timer>(ctx.app.loop(), [this] { finishHide(); });
    if (!noticeTimer_) {
        noticeTimer_ = std::make_unique<wayland::Timer>(ctx.app.loop(), [this] {
            clearNotice();
            if (visible_) refresh();
        });
    }
    return true;
}

void PanelSurface::placeComposer(double x, double y, double width) {
    field->setFrame({x, y, width - kComposer - kEdge, kComposer});
    send->setFrame({x + width - kComposer, y, kComposer, kComposer});
    const bool stops = task() && task()->running();
    if (stops != sendStops_) setIcon(send, stops ? "stop.fill" : "arrow.up", kComposer);
    sendStops_ = stops;
}

void PanelSurface::setHint(const std::string &text) { field->setPlaceholder(text); }

double PanelSurface::placeNotice(const std::string &message, double x, double bottom, double width) {
    noticeIcon_->setHidden(message.empty());
    noticeText_->setHidden(message.empty());
    if (message.empty()) return 0;
    noticeText_->setText(message);
    placeIcon(noticeIcon_, {x, bottom - 16, 16, 16});
    noticeText_->setFrame({x + 21, bottom - 16, width - 21, 16});
    return 16 + 10;
}

void PanelSurface::show() {
    if (!host_) return;
    closeTimer_->stop();
    fade_.cancel();
    const bool entering = !visible_;
    visible_ = true;
    if (entering) {
        if (service) {
            observe(service->changed, [this] { update(); });
            observe(service->delta, [this](const auto &id, const auto &) {
                if (id == taskId) update();
            });
        }
        opened();
    }
    update();
    if (entering) {
        if (!host_->isShown()) {
            glass_->setAlpha(.01);
            View::performWithoutAnimation([&] { sheet->setFrame({0, kTravel, width, sheet->bounds().size.height}); });
        }
        host_->show();
        fade_ = View::animate(kEnter, 0, AnimationCurve::EaseOut, [&] { glass_->setAlpha(1); });
        travel_ = View::animate(kEnter, 0, AnimationCurve::EaseOut,
                                [&] { sheet->setFrame({0, 0, width, sheet->bounds().size.height}); });
    } else {
        glass_->setAlpha(1);
    }
    field->becomeFirstResponder();
    host_->textInputStateDidChange();
}

void PanelSurface::update() {
    if (!visible_) return;
    refresh();
    loadAnswer();
}

void PanelSurface::resizeSheet(double height, bool animate) {
    height = std::min(maxHeight, std::ceil(height));
    const ipr::Rect frame{margin, margin + maxHeight - height, width, height};
    host_->surface().setInputRegion(std::vector<wayland::Rect>{{margin, frame.origin.y, width, height}});
    if (glass_->bounds().size == frame.size) return;
    resize_.cancel();
    auto grow = [&] {
        glass_->setFrame(frame);
        // Wherever it is on its way in.
        const double top = sheet->center().y - sheet->bounds().size.height / 2;
        sheet->setFrame({0, top, width, height});
        glass_->layoutIfNeeded();
    };
    if (animate && host_->isShown()) resize_ = View::animate(.16, 0, AnimationCurve::EaseOut, grow);
    else View::performWithoutAnimation(grow);
}

void PanelSurface::suspend() {
    if (!std::exchange(visible_, false)) return;
    setBusy(spinner, false);
    closing();
    for (auto &stop : disconnect_) stop();
    disconnect_.clear();
    clearNotice();
    loading_.clear();
    host_->surface().setInputRegion(std::vector<wayland::Rect>{});
    field->resignFirstResponder();
    host_->textInputStateDidChange();
}

void PanelSurface::hide() {
    if (!visible_) return;
    suspend();
    fade_.cancel();
    fade_ = View::animate(kLeave, 0, AnimationCurve::EaseOut, [&] { glass_->setAlpha(0); });
    closeTimer_->start(std::chrono::milliseconds(std::lround(kLeave * 1000) + 15));
}

void PanelSurface::finishHide() {
    if (visible_ || !host_) return;
    fade_.cancel();
    resize_.cancel();
    travel_.cancel();
    if (closeTimer_) closeTimer_->stop();
    if (noticeTimer_) noticeTimer_->stop();
    frames_ += host_->surface().stats().presents;
    auto oldHost = std::move(host_);
    oldHost->hide();
    teardown();
    root.reset();
    glass_.reset();
    sheet.reset();
    field.reset();
    spinner.reset();
    send.reset();
    noticeText_.reset();
    noticeIcon_.reset();
    sendStops_ = false;
    loading_.clear();
    oldHost.reset();
    ::malloc_trim(0);
}

void PanelSurface::transfer(Action openOther) {
    // A hand-off must never put two overlapping compositor cards in one
    // frame. Leave the current pointer dispatch before moving the keyboard.
    suspend();
    ctx.app.loop().post([this, life = lifetime(), openOther = std::move(openOther)] {
        if (life.expired() || visible_) return;
        finishHide();
        openOther();
    });
}

void PanelSurface::shutdown() {
    if (!life_) return;
    life_.reset();
    suspend();
    closeTimer_.reset();
    noticeTimer_.reset();
    clipboard_.reset();
    finishHide();
}

uint64_t PanelSurface::presents() const {
    return frames_ + (host_ ? host_->surface().stats().presents : 0);
}

void PanelSurface::setAppearance(bool light) {
    light_ = light;
    if (host_) host_->setAppearance(light ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
}

const AgentTask *PanelSurface::task() const {
    return service && !taskId.empty() ? service->task(taskId) : nullptr;
}

void PanelSurface::loadAnswer() {
    const auto *selected = task();
    if (!selected || !selected->outputTruncated || selected->running()) {
        loading_.clear();
        return;
    }
    if (loading_ != taskId) {
        loading_ = taskId;
        service->loadFull(taskId);
    }
}

void PanelSurface::setDraft(const std::string &text) {
    field->setText(text);
    host_->textInputStateDidChange();
}

void PanelSurface::ask(os_services::AgentAsk question) {
    if (!visible_ || asking || os_services::trim(question.prompt).empty()) return;
    if (!online()) {
        notify("에이전트에 연결하지 못했습니다");
        return;
    }
    clearNotice();
    asking = true;
    // A click, unlike Return, can arrive with a live Hangul syllable. Submit
    // displayText(), then reset the IME transaction without refocusing on
    // engine/context changes or rebuilding the LinuxTextField.
    if (!field->preedit().empty()) {
        field->resignFirstResponder();
        host_->textInputStateDidChange();
        field->becomeFirstResponder();
    }
    setDraft({});
    const auto previous = taskId;
    service->ask(question, [this, life = lifetime(), previous, draft = question.prompt](bool ok, const auto &id) {
        if (life.expired()) return;
        asking = false;
        if (taskId != previous && !previous.empty()) return;
        if (ok) {
            taskId = id;
        } else {
            if (field && field->displayText().empty()) setDraft(draft);
            if (visible_) notify(id);
        }
        update();
    });
}

void PanelSurface::cancelTask() {
    if (!online() || !task() || !task()->running()) return;
    service->cancel(taskId, [this, life = lifetime()](bool ok, const auto &reply) {
        if (!life.expired() && visible_ && !ok) notify(reply["error"].string("작업을 멈추지 못했습니다"));
    });
}

void PanelSurface::clearNotice() {
    if (noticeTimer_) noticeTimer_->stop();
    notice.clear();
}

bool PanelSurface::copied() const { return notice == kCopied; }

void PanelSurface::notify(std::string message) {
    notice = std::move(message);
    if (visible_) {
        refresh();
        noticeTimer_->start(2200ms);
    }
}

void PanelSurface::copyAnswer() {
    if (const auto *selected = task()) copyText(answerText(*selected));
}

void PanelSurface::copyText(std::string_view text) {
    if (text.empty()) return;
    if (!clipboard_) clipboard_ = std::make_unique<Clipboard>(ctx.app.loop());
    // Avoid argv length limits, disk files, and exposing the answer in ps.
    const int fd = memfd_create("agent-clipboard", MFD_CLOEXEC);
    std::shared_ptr<FILE> buffer(fd < 0 ? nullptr : fdopen(fd, "w+"), [](FILE *f) { if (f) fclose(f); });
    if (fd >= 0 && !buffer) close(fd);
    if (!buffer || fwrite(text.data(), 1, text.size(), buffer.get()) != text.size() || fflush(buffer.get()) != 0) {
        notify("복사하지 못했습니다");
        return;
    }
    const auto source = "/proc/" + std::to_string(getpid()) + "/fd/" + std::to_string(fd);
    clipboard_->runner.run({"sh", "-c", "exec wl-copy --type 'text/plain;charset=utf-8' < \"$1\"", "copy", source},
        [this, buffer, life = lifetime()](const auto &result) {
            if (!life.expired() && visible_) notify(result.ok() ? kCopied : "복사하지 못했습니다");
        });
}

void PanelSurface::paste() {
    if (!clipboard_) clipboard_ = std::make_unique<Clipboard>(ctx.app.loop());
    clipboard_->runner.run({"wl-paste", "--no-newline", "--type", "text"},
        [this, life = lifetime()](const auto &result) {
            if (!life.expired() && visible_ && result.ok()) {
                field->endComposition();
                field->commitText(result.out);
                host_->textInputStateDidChange();
            }
        });
}

bool PanelSurface::handleKey(const wayland::KeyInput &event) {
    if (!visible_) return true;
    if (!event.pressed) return false;
    if (key(event)) return true;
    if (event.keysym == XKB_KEY_Escape) {
        if (!field->preedit().empty()) {
            // The syllable first: it stays as text, and the next Escape is the panel's.
            field->resignFirstResponder();
            host_->textInputStateDidChange();
            field->becomeFirstResponder();
            return true;
        }
        hide();
        return true;
    }
    if (!(event.modifiers & wayland::ModifierControl)) return false;
    if (event.keysym == XKB_KEY_v || event.keysym == XKB_KEY_V) {
        if (!event.repeats) paste();
        return true;
    }
    if (event.keysym == XKB_KEY_c || event.keysym == XKB_KEY_C) {
        const auto [start, end] = std::minmax({field->anchor(), field->caret()});
        if (start != end) copyText(std::string_view(field->text()).substr(start, end - start));
        else copyAnswer();
        return true;
    }
    return false;
}

} // namespace os_shell::agent
