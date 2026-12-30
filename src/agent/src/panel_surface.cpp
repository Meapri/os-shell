#include "panel_surface.hpp"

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
}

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

PanelSurface::PanelSurface(ShellContext &context, Style style)
    : ctx(context), service(context.services.agent), style_(style), light_(context.isLight()) {}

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

bool PanelSurface::prepare(wayland::LayerConfig config) {
    if (!life_) return false;
    if (host_) return true;
    width = config.size.width;
    maxHeight = config.size.height;
    // Leave space for the outer refraction. Only the glass itself takes input.
    config.size.width += margin * 2;
    config.size.height += margin * 2;
    if (config.anchors & wayland::AnchorTop) config.margins.top -= margin;
    config.exclusiveZone = 0; // inside of what the bar reserves
    config.keyboard = wayland::KeyboardInteractivity::Exclusive;
    host_ = LinuxHost::createPanel(ctx.app, config, ctx.makeBackend(), [this] {
        root = std::make_shared<ViewController>();
        auto canvas = std::make_shared<View>();
        root->setView(canvas);
        glass_ = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(GlassEffectStyle::Regular));
        glass_->setContinuousCornerRadius(style_.radius);
        glass_->setFrame({margin, margin, width, maxHeight});
        canvas->addSubview(glass_);
        sheet = place(glass_->contentView(), std::make_shared<View>(), {0, 0, width, maxHeight});
        sheet->setTintColor(ink::point());
        field = makeField(style_.fieldSize);
        field->setOnChange([this](LinuxTextField &) { draftChanged(); });
        field->setOnSubmit([this](LinuxTextField &) {
            if (visible_ && !asking && (!task() || !task()->running())) submit();
        });
        hint = InkText::create(font(style_.fieldSize), ink::sub());
        spinner = std::make_shared<ActivityIndicatorView>();
        spinner->setColor(ink::primary());
        spinner->setHidesWhenStopped(true);
        send = InkButton::create({.icon = "arrow.up", .color = ink::sub()}, [this] {
            if (task() && task()->running()) cancelTask();
            else if (!asking) submit();
        });
        build();
        return root;
    });
    host_->setGlassProfile(glass_, wayland::GlassProfile::Regular);
    host_->setAppearance(light_ ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
    host_->setAdaptiveAppearance(true);
    host_->setKeyHandler([this](const auto &event) { return handleKey(event); });
    host_->setClosedHandler([this] { suspend(); });
    closeTimer_ = std::make_unique<wayland::Timer>(ctx.app.loop(), [this] { finishHide(); });
    noticeTimer_ = std::make_unique<wayland::Timer>(ctx.app.loop(), [this] {
        clearNotice();
        if (visible_) refresh();
    });
    return true;
}

void PanelSurface::placeEditor(const ViewPtr &parent, ipr::Rect frame) {
    constexpr double button = 40;
    const auto [origin, size] = frame;
    const ipr::Rect text{origin.x, origin.y, size.width - button - 12, size.height};
    place(parent, hint, text);
    place(parent, field, text);
    place(parent, send, {origin.x + size.width - button, origin.y + (size.height - button) / 2, button, button});
}

void PanelSurface::setHint(const std::string &text) {
    hint->setText(text);
}

void PanelSurface::draftChanged() {
    hint->setHidden(!field->displayText().empty());
    updateSend();
}

// Filled only when pressing it does something: sending a draft, or stopping what runs.
void PanelSurface::updateSend() {
    const bool running = task() && task()->running();
    const bool ready = !os_services::trim(field->displayText()).empty();
    const std::string state = asking ? "ellipsis" : running ? "stop.fill" : ready && online() ? "arrow.up" : "";
    if (state == sendState_ && !send->look().icon.empty()) return;
    sendState_ = state;
    send->setLook({.icon = state.empty() ? "arrow.up" : state, .color = ink::sub(), .iconSize = 18,
                   .solid = running || state == "arrow.up"});
    send->setEnabled(!state.empty() && !asking);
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
            View::performWithoutAnimation([&] { sheet->setFrame({0, style_.travel, width, maxHeight}); });
        }
        host_->show();
        fade_ = View::animate(style_.enter, 0, AnimationCurve::EaseOut, [&] { glass_->setAlpha(1); });
        travel_ = View::animate(style_.enter, 0, AnimationCurve::EaseOut,
                                [&] { sheet->setFrame({0, 0, width, maxHeight}); });
    } else {
        glass_->setAlpha(1);
    }
    field->becomeFirstResponder();
    host_->textInputStateDidChange();
}

void PanelSurface::update() {
    if (!visible_) return;
    refresh();
    const bool running = task() && task()->running();
    setBusy(spinner, running && !spinner->superview()->isHidden());
    draftChanged();
    loadAnswer();
}

void PanelSurface::resizeSheet(double height, bool animate) {
    const ipr::Rect frame{margin, margin, width, std::min(maxHeight, height)};
    host_->surface().setInputRegion(std::vector<wayland::Rect>{{margin, margin, width, frame.size.height}});
    if (glass_->bounds().size == frame.size) return;
    resize_.cancel();
    auto grow = [&] {
        glass_->setFrame(frame);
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
    fade_ = View::animate(style_.leave, 0, AnimationCurve::EaseOut, [&] { glass_->setAlpha(0); });
    closeTimer_->start(std::chrono::milliseconds(std::lround(style_.leave * 1000) + 15));
}

void PanelSurface::finishHide() {
    if (visible_ || !host_) return;
    fade_.cancel();
    resize_.cancel();
    travel_.cancel();
    host_->hide();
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
    if (host_) frames_ = host_->surface().stats().presents;
    host_.reset();
}

uint64_t PanelSurface::presents() const {
    return host_ ? host_->surface().stats().presents : frames_;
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
    draftChanged();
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
            if (field->displayText().empty()) setDraft(draft);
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
            if (!life.expired() && visible_) notify(result.ok() ? "복사했습니다" : "복사하지 못했습니다");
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
            draftChanged();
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
