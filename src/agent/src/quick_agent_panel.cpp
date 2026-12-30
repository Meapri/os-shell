#include "os_shell/agent/quick_agent_panel.hpp"

#include "agent_logic.hpp"
#include "panel_surface.hpp"
#include "transcript_view.hpp"
#include "widgets.hpp"

#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "UiUi/Views/SegmentedControl/SegmentedControl.h"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>

namespace os_shell {

using namespace uiui;
using namespace agent;
using os_services::AgentTask;

namespace {
constexpr double kWidth = 660;
constexpr double kCompactHeight = 210;
constexpr double kExpandedHeight = 440;
constexpr double kInset = 20;
constexpr double kRow = 32;

constexpr std::array kEngines{"claude", "codex", "agy"};

struct QuickPrompt {
    const char *title;
    const char *prompt;
    // Needs a text to work on. Without one attached, this is where the user types it.
    const char *fill = nullptr;
    bool screenshot = false;
};

constexpr std::array kQuickPrompts{
    QuickPrompt{"선택 요약", "선택한 텍스트의 핵심을 간결하게 요약해 줘.", "다음 내용을 요약해 줘: "},
    QuickPrompt{
        "자연스럽게 번역",
        "선택한 텍스트를 자연스럽게 번역해 줘. 한국어면 영어로, 다른 언어면 한국어로.",
        "다음 내용을 자연스럽게 번역해 줘: "
    },
    QuickPrompt{
        "현재 화면 분석", "지금 화면에 보이는 내용을 분석하고 중요한 점을 알려 줘.", nullptr, true
    },
    QuickPrompt{
        "열린 창 정리",
        "열려 있는 창을 살펴보고 작업 공간별로 보기 좋게 정리해 줘. 창을 닫지는 마."
    },
};

ipr::Rect middle(double x, double top, double height, ipr::Size size) {
    return {x, top + (height - size.height) / 2, size.width, size.height};
}
} // namespace

struct QuickAgentPanel::Impl {
    ShellContext &context;
    PanelSurface surface;
    // Outlived by replies of the daemon that arrive after the panel is gone.
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    int changedHandler = 0;
    int deltaHandler = 0;

    // ---- State ----

    std::string engine;
    bool deep = false;
    ContextFlags flags;
    std::string taskId;
    std::string question;
    // Sent, and not a task yet.
    bool pending = false;
    std::string error;
    // The next question starts a new conversation.
    bool fresh = true;
    // Still running when the panel closed, and finished since.
    bool awaited = false;
    bool unseen = false;
    std::string notice;
    unsigned requests = 0;
    bool pinging = false;

    // ---- Views, built with the first opening ----

    std::shared_ptr<StatusDot> onlineDot;
    std::shared_ptr<Label> title, onlineLabel, noticeLabel, questionLabel, offlineLabel;
    std::shared_ptr<SegmentedControl> engineControl, laneControl;
    std::shared_ptr<LinuxTextField> field;
    const char *placeholder = nullptr;
    std::shared_ptr<Chip> sendButton, windowChip, selectionChip, clipboardChip, screenshotChip;
    std::shared_ptr<View> quickRow, offlineRow, answerView;
    std::shared_ptr<Chip> reconnectButton;
    std::shared_ptr<Chip> activityChip;
    std::shared_ptr<ActivityIndicatorView> spinner;
    std::shared_ptr<TranscriptView> transcript;
    std::shared_ptr<Chip> stopButton, followUpButton, retryButton, copyButton, hubButton, newChatButton;

    explicit Impl(ShellContext &shell)
        : context(shell), surface(shell, wayland::panels::quickAgent({int(kWidth), int(kExpandedHeight)})) {
        surface.build = [this] { build(); };
        surface.onEscape = [this] { hide(); };
        surface.onKey = [this](const wayland::KeyInput &key) { return handleKey(key); };
        surface.onHidden = [this] { didHide(); };
        surface.setSheetHeight(kCompactHeight, false);
        if (auto *service = agent()) {
            changedHandler = service->changed.connect([this] { serviceDidChange(); });
            deltaHandler = service->delta.connect([this](const std::string &id, const std::string &) {
                if (id == taskId && surface.isOpen()) {
                    showAnswer();
                }
            });
        }
    }

    ~Impl() {
        disconnect();
    }

    void disconnect() {
        *alive = false;
        if (auto *service = agent()) {
            service->changed.disconnect(std::exchange(changedHandler, 0));
            service->delta.disconnect(std::exchange(deltaHandler, 0));
        }
        surface.close(false);
    }

    os_services::AgentService *agent() const {
        return context.services.agent;
    }

    const AgentTask *task() const {
        return agent() && !taskId.empty() ? agent()->task(taskId) : nullptr;
    }

    bool online() const {
        return agent() && agent()->online();
    }

    bool isBusy() const {
        const auto *shown = task();
        return pending || (shown && shown->running());
    }

    bool isExpanded() const {
        return pending || !error.empty() || task();
    }

    // ---- Opening and closing ----

    void open(const std::string &prompt) {
        if (!*alive) {
            return;
        }
        if (surface.isOpen()) {
            if (!prompt.empty()) {
                setDraft(prompt);
            }
            return;
        }
        if (fresh || !(isBusy() || unseen)) {
            forgetConversation();
        }
        awaited = unseen = false;
        notice.clear();
        deep = false;
        flags = {};
        engine = agent() ? agent()->status().defaultEngine : "";
        if (engine.empty()) {
            engine = kEngines.front();
        }
        const bool grown = isExpanded();
        surface.setSheetHeight(grown ? kExpandedHeight : kCompactHeight, false);
        surface.open();
        setDraft(prompt);
        refresh();
        field->becomeFirstResponder();
        surface.host()->textInputStateDidChange();
        if (!online()) {
            reconnect();
        }
    }

    void hide() {
        if (surface.isOpen()) {
            awaited = !fresh && isBusy();
            surface.close();
        }
    }

    void didHide() {
        if (transcript) {
            // Shown again from the task, if at all.
            transcript->clear();
            spinner->stopAnimating();
            field->setText({});
        }
    }

    void forgetConversation() {
        ++requests;
        taskId.clear();
        question.clear();
        error.clear();
        pending = false;
        awaited = unseen = false;
        fresh = true;
    }

    void newChat() {
        forgetConversation();
        notice.clear();
        refresh();
    }

    void setDraft(const std::string &text) {
        surface.resetComposition(*field);
        field->setText(text);
        surface.host()->textInputStateDidChange();
    }

    // ---- Asking ----

    std::string sessionId() const {
        const auto *shown = task();
        return shown && !shown->running() ? followUpSession(shown, engine) : std::string();
    }

    void sendDraft(bool asDeep) {
        send(field->displayText(), asDeep);
    }

    void send(const std::string &text, bool asDeep) {
        if (text.find_first_not_of(" \t\n") == text.npos) {
            return;
        }
        if (isBusy()) {
            tell("응답이 끝나면 이어서 질문할 수 있어요");
            return;
        }
        if (!agent()) {
            tell("에이전트에 연결할 수 없어요");
            return;
        }
        const auto ask = makeAsk(text, engine, asDeep, sessionId(), flags);
        const unsigned request = ++requests;
        question = text;
        pending = true;
        fresh = false;
        taskId.clear();
        error.clear();
        notice.clear();
        flags.screenshot = false; // one picture per question
        setDraft({});
        agent()->ask(ask, [this, request, alive = std::weak_ptr(alive), text](bool ok, const std::string &reply) {
            const auto living = alive.lock();
            if (!living || !*living || request != requests) {
                return;
            }
            pending = false;
            if (ok) {
                taskId = reply;
            } else {
                error = reply;
                // For another try, unless something new is being typed.
                if (field && surface.isOpen() && field->displayText().empty()) {
                    setDraft(text);
                }
            }
            serviceDidChange();
        });
        refresh();
    }

    void runQuickPrompt(const QuickPrompt &quick) {
        if (quick.fill && !flags.selection && !flags.clipboard) {
            setDraft(quick.fill);
            refresh();
            return;
        }
        flags.screenshot = flags.screenshot || quick.screenshot;
        send(quick.prompt, deep);
    }

    void tell(std::string message) {
        notice = std::move(message);
        refresh();
    }

    // Nothing here is lost when the daemon is only starting: the service finds it by itself.
    void reconnect() {
        if (!agent() || pinging) {
            return;
        }
        pinging = true;
        agent()->ping([this, alive = std::weak_ptr(alive)](bool ok, const os_services::Json &) {
            const auto living = alive.lock();
            if (!living || !*living) {
                return;
            }
            pinging = false;
            if (ok && !agent()->online()) {
                // It runs, but the service gave up on its event stream.
                agent()->start();
            }
            refresh();
        });
        refresh();
    }

    void openHub() {
        const std::string id = taskId;
        fresh = true;
        hide();
        if (context.actions.openAgentHub) {
            context.actions.openAgentHub(id);
        }
    }

    // ---- Input ----

    bool handleKey(const wayland::KeyInput &key) {
        const bool control = key.modifiers & wayland::ModifierControl;
        const bool other = key.modifiers & (wayland::ModifierAlt | wayland::ModifierLogo);
        if ((key.keysym == XKB_KEY_Return || key.keysym == XKB_KEY_KP_Enter) && !other) {
            if (!key.repeats) {
                sendDraft(deep || (key.modifiers & wayland::ModifierShift));
            }
            return true;
        }
        if (control && !other && (key.keysym == XKB_KEY_v || key.keysym == XKB_KEY_V)) {
            surface.pasteInto(field);
            return true;
        }
        if (control && !other && (key.keysym == XKB_KEY_c || key.keysym == XKB_KEY_C)) {
            copySelection();
            return true;
        }
        return false;
    }

    void copySelection() {
        const std::pair<size_t, size_t> ends = std::minmax({field->anchor(), field->caret()});
        const auto [from, to] = ends;
        if (from != to) {
            surface.copy(field->text().substr(from, to - from));
        } else if (transcript && !transcript->text().empty()) {
            surface.copy(transcript->text());
        }
    }

    void toggle(bool ContextFlags::*flag) {
        flags.*flag = !(flags.*flag);
        refresh();
    }

    // ---- Views ----

    template <typename V> std::shared_ptr<V> add(std::shared_ptr<V> view, const std::shared_ptr<View> &parent) {
        parent->addSubview(view);
        return view;
    }

    std::shared_ptr<Chip> button(
        Chip::Style style,
        const char *name,
        const char *symbolName,
        const std::shared_ptr<View> &parent,
        std::function<void()> tap
    ) {
        auto chip = add(Chip::create(style, name, symbolName), parent);
        chip->onTap(std::move(tap));
        return chip;
    }

    void build() {
        const auto &content = surface.content();
        // Header
        auto glyph = add(std::make_shared<ImageView>(symbol("sparkles", 19, ImageSymbolWeight::Semibold)), content);
        glyph->setTintColor(ink::primary());
        glyph->setUserInteractionEnabled(false);
        const auto glyphSize = glyph->sizeThatFits({});
        place(*glyph, middle(kInset, 16, kRow, glyphSize));
        title = add(makeLabel(font(17, FontWeight::Bold), ink::primary(), "에이전트"), content);
        double x = kInset + glyphSize.width + 8;
        place(*title, {x, 16, textWidth(*title), kRow});
        x += textWidth(*title) + 9;
        onlineDot = add(StatusDot::create(), content);
        place(*onlineDot, middle(x, 16, kRow, {StatusDot::kSize, StatusDot::kSize}));
        onlineLabel = add(makeLabel(font(12.5, FontWeight::Medium), ink::muted()), content);
        place(*onlineLabel, {x + StatusDot::kSize + 6, 16, 90, kRow});

        constexpr double laneWidth = 128;
        constexpr double engineWidth = 216;
        laneControl = add(std::make_shared<SegmentedControl>(), content);
        laneControl->setSegments({{"Fast", nullptr}, {"Deep", nullptr}});
        place(*laneControl, {kWidth - 16 - laneWidth, 16, laneWidth, kRow});
        laneControl->addAction(
            [this](const std::shared_ptr<Control> &) {
                deep = laneControl->selectedSegmentIndex() == size_t(1);
                refresh();
            },
            ControlEvent::ValueChanged
        );
        engineControl = add(std::make_shared<SegmentedControl>(), content);
        std::vector<Segment> segments;
        for (const char *name : kEngines) {
            segments.push_back({engineName(name), nullptr});
        }
        engineControl->setSegments(std::move(segments));
        place(*engineControl, {kWidth - 16 - laneWidth - 10 - engineWidth, 16, engineWidth, kRow});
        engineControl->addAction(
            [this](const std::shared_ptr<Control> &) {
                if (const auto index = engineControl->selectedSegmentIndex(); index && *index < kEngines.size()) {
                    chooseEngine(kEngines[*index]);
                }
            },
            ControlEvent::ValueChanged
        );

        // Prompt
        constexpr double fieldHeight = 48;
        auto well = add(makeFill(ink::subtle(), fieldHeight / 2), content);
        well->setUserInteractionEnabled(true);
        place(*well, {16, 60, kWidth - 32, fieldHeight});
        field = add(makePromptField(), well);
        field->setFont(font(16));
        field->setTextColor(ink::primary());
        field->setTintColor(ink::accent());
        field->setContentInsets({0, 18, 0, 8});
        field->setFrame({0, 0, kWidth - 32 - fieldHeight, fieldHeight});
        field->setOnChange([this](LinuxTextField &) {
            notice.clear();
            refresh();
        });
        sendButton = button(Chip::Style::Accent, "", "arrow.up", well, [this] {
            if (isBusy()) {
                cancel();
            } else {
                sendDraft(deep);
            }
        });
        sendButton->setFontSize(16);
        place(*sendButton, {kWidth - 32 - 42, 6, 36, 36});

        // What goes along
        const auto contextChip = [&](const char *name, const char *symbolName, bool ContextFlags::*flag) {
            return button(Chip::Style::Toggle, name, symbolName, content, [this, flag] { toggle(flag); });
        };
        windowChip = contextChip("현재 창", "macwindow", &ContextFlags::window);
        selectionChip = contextChip("선택 영역", "textformat", &ContextFlags::selection);
        clipboardChip = contextChip("클립보드", "doc.on.clipboard", &ContextFlags::clipboard);
        screenshotChip = contextChip("스크린샷", "camera", &ContextFlags::screenshot);
        x = 16;
        for (const auto &chip : {windowChip, selectionChip, clipboardChip, screenshotChip}) {
            const double width = chip->fittingWidth();
            place(*chip, {x, 120, width, 30});
            x += width + 8;
        }
        noticeLabel = add(makeLabel(font(12.5, FontWeight::Medium), ink::muted()), content);
        noticeLabel->setTextAlignment(TextAlignment::Right);
        place(*noticeLabel, {x + 4, 120, kWidth - 20 - x - 4, 30});

        // Below: prompts to start with, or the answer
        quickRow = add(std::make_shared<View>(), content);
        place(*quickRow, {0, 162, kWidth, kRow});
        x = 16;
        for (const auto &quick : kQuickPrompts) {
            auto chip = button(Chip::Style::Ghost, quick.title, nullptr, quickRow, [this, &quick] {
                runQuickPrompt(quick);
            });
            const double width = chip->fittingWidth();
            place(*chip, {x, 0, width, 30});
            x += width + 4;
        }
        offlineRow = add(std::make_shared<View>(), content);
        place(*offlineRow, {0, 162, kWidth, kRow});
        auto warning = add(std::make_shared<ImageView>(symbol("wifi.slash", 14, ImageSymbolWeight::Semibold)), offlineRow);
        warning->setTintColor(ink::amber());
        warning->setUserInteractionEnabled(false);
        const auto warningSize = warning->sizeThatFits({});
        place(*warning, middle(24, 0, 30, warningSize));
        offlineLabel = add(makeLabel(font(13.5, FontWeight::Medium), ink::primary()), offlineRow);
        place(*offlineLabel, {24 + warningSize.width + 8, 0, 400, 30});
        reconnectButton = button(Chip::Style::Subtle, "다시 연결", "arrow.clockwise", offlineRow, [this] { reconnect(); });
        const double reconnectWidth = reconnectButton->fittingWidth();
        place(*reconnectButton, {kWidth - 16 - reconnectWidth, 0, reconnectWidth, 30});
        buildAnswer();
    }

    void buildAnswer() {
        // In the coordinates of the expanded sheet, which uncovers it.
        answerView = add(std::make_shared<View>(), surface.content());
        place(*answerView, {0, 162, kWidth, kExpandedHeight - 162});
        auto line = add(makeFill(ink::hairline()), answerView);
        place(*line, {0, 0, kWidth, 1});
        questionLabel = add(makeLabel(font(14, FontWeight::Semibold), ink::secondary()), answerView);
        spinner = add(std::make_shared<ActivityIndicatorView>(), answerView);
        spinner->setColor(ink::secondary());
        activityChip = add(Chip::create(Chip::Style::Badge, ""), answerView);
        activityChip->setFontSize(12.5);
        transcript = add(TranscriptView::create(TranscriptView::Style::Answer), answerView);
        place(*transcript, {kInset, 46, kWidth - kInset - 10, 278 - 46 - 54});
        constexpr double top = 278 - 44;
        stopButton = button(Chip::Style::Destructive, "중지", "stop.fill", answerView, [this] { cancel(); });
        followUpButton = button(Chip::Style::Subtle, "후속 질문", "message", answerView, [this] {
            fresh = false;
            field->becomeFirstResponder();
            tell("대화를 이어가요");
        });
        retryButton = button(Chip::Style::Subtle, "다시 시도", "arrow.clockwise", answerView, [this] { retry(); });
        copyButton = button(Chip::Style::Subtle, "복사", "doc.on.doc", answerView, [this] {
            surface.copy(transcript->text());
            tell("답변을 복사했어요");
        });
        hubButton = button(Chip::Style::Subtle, "에이전트 허브에서 보기", "rectangle.on.rectangle", answerView, [this] {
            openHub();
        });
        newChatButton = button(Chip::Style::Ghost, "새 대화", "square.and.pencil", answerView, [this] { newChat(); });
        for (const auto &chip : {stopButton, followUpButton, retryButton, copyButton, hubButton, newChatButton}) {
            place(*chip, {0, top, chip->fittingWidth(), 30});
        }
    }

    void chooseEngine(const std::string &name) {
        engine = name;
        if (online()) {
            agent()->setDefaultEngine(name);
        }
        refresh();
    }

    void cancel() {
        if (task() && task()->running()) {
            agent()->cancel(taskId);
        }
    }

    void retry() {
        const auto *shown = task();
        const std::string again = shown ? shown->prompt : question;
        if (field->displayText() == again) {
            setDraft({});
        }
        send(again, shown ? shown->lane == "deep" : deep);
    }

    // ---- Following the service ----

    void serviceDidChange() {
        if (!surface.isOpen()) {
            unseen = unseen || (awaited && !isBusy());
            return;
        }
        // The default engine is first known once the daemon has answered.
        if (engine.empty() && agent()) {
            engine = agent()->status().defaultEngine;
        }
        refresh();
    }

    void showAnswer() {
        const auto *shown = task();
        if (!shown) {
            transcript->show("", "", false);
            transcript->setError(error);
            return;
        }
        const bool waits = shown->running();
        transcript->show(shown->id, answerText(*shown), waits);
        transcript->setError(shown->error);
        activityChip->setTitle(activity(*shown));
        if (waits != spinner->isAnimating()) {
            waits ? spinner->startAnimating() : spinner->stopAnimating();
        }
        layoutActivity();
    }

    void layoutActivity() {
        const double width = std::min(activityChip->fittingWidth(), 330.0);
        const double chipX = kWidth - 16 - width;
        place(*activityChip, {chipX, 12, width, 24});
        double end = chipX - 10;
        if (spinner->isAnimating()) {
            place(*spinner, {end - 16, 16, 16, 16});
            end -= 26;
        }
        place(*questionLabel, {kInset, 12, std::max(0.0, end - kInset), 24});
    }

    void refresh() {
        if (!surface.isBuilt() || !surface.isOpen()) {
            return;
        }
        const bool connected = online();
        const auto *shown = task();
        const bool running = shown && shown->running();
        const bool busy = isBusy();

        onlineDot->setColor(connected ? ink::green() : ink::red());
        setText(*onlineLabel, connected ? "" : pinging ? "연결 중" : "오프라인");
        const auto &available = agent() ? agent()->status().availableEngines : std::vector<std::string>{};
        for (size_t index = 0; index < kEngines.size(); ++index) {
            const bool installed =
                available.empty() || std::ranges::find(available, kEngines[index]) != available.end();
            if (engineControl->segments()[index].enabled != installed) {
                engineControl->setSegmentEnabled(installed, index);
            }
            if (engine == kEngines[index] && engineControl->selectedSegmentIndex() != index) {
                engineControl->setSelectedSegmentIndex(index);
            }
        }
        if (laneControl->selectedSegmentIndex() != size_t(deep)) {
            laneControl->setSelectedSegmentIndex(size_t(deep));
        }

        const bool continues = !sessionId().empty();
        const char *hint = busy        ? "응답이 끝나면 이어서 질문할 수 있어요"
                           : continues ? "이어서 질문해 보세요 (Enter 전송 · Esc 닫기)"
                                       : "무엇을 도와드릴까요? (Enter 전송 · Esc 닫기)";
        if (placeholder != hint) {
            placeholder = hint;
            field->setPlaceholder(hint);
        }
        sendButton->setSymbol(busy ? "stop.fill" : "arrow.up");
        const bool sendable = running || (!pending && !field->displayText().empty());
        if (sendButton->isEnabled() != sendable) {
            sendButton->setEnabled(sendable);
        }
        select(*windowChip, flags.window);
        select(*selectionChip, flags.selection);
        select(*clipboardChip, flags.clipboard);
        select(*screenshotChip, flags.screenshot);
        setText(*noticeLabel, notice);

        const bool expanded = isExpanded();
        setHidden(*quickRow, expanded || !connected);
        setHidden(*offlineRow, expanded || connected);
        setText(*offlineLabel, pinging ? "에이전트에 연결하는 중이에요" : "에이전트 데몬(os-agentd)에 연결할 수 없어요");
        reconnectButton->setEnabled(!pinging);
        setHidden(*answerView, !expanded);
        if (expanded) {
            setText(*questionLabel, oneLine(shown ? shown->prompt : question));
            if (!shown) {
                activityChip->setTitle(pending ? "작업을 시작하는 중" : "오류");
                pending ? spinner->startAnimating() : spinner->stopAnimating();
                layoutActivity();
            }
            activityChip->setSymbol(running && !shown->currentTool.empty() ? "terminal" : nullptr);
            showAnswer();
            layoutFooter(shown, running);
        } else {
            spinner->stopAnimating();
        }
        surface.setSheetHeight(expanded ? kExpandedHeight : kCompactHeight, true);
    }

    void layoutFooter(const AgentTask *shown, bool running) {
        const bool finished = shown && !running;
        const bool failed = (!pending && !error.empty()) || (shown && shown->status == "error");
        setHidden(*stopButton, !running);
        setHidden(*followUpButton, !finished || failed || followUpSession(shown, engine).empty());
        setHidden(*retryButton, !failed);
        setHidden(*copyButton, !finished || transcript->text().empty());
        setHidden(*hubButton, !shown);
        setHidden(*newChatButton, pending);
        double x = 16;
        for (const auto &chip : {stopButton, followUpButton, retryButton, copyButton, hubButton}) {
            if (!chip->isHidden()) {
                const auto size = chip->bounds().size;
                place(*chip, {x, 278 - 44, size.width, size.height});
                x += size.width + 8;
            }
        }
        const auto size = newChatButton->bounds().size;
        place(*newChatButton, {kWidth - 16 - size.width, 278 - 44, size.width, size.height});
    }

    static void setText(Label &label, const std::string &text) {
        if (label.text() != text) {
            label.setText(text);
        }
    }

    static void setHidden(View &view, bool hidden) {
        if (view.isHidden() != hidden) {
            view.setHidden(hidden);
        }
    }

    static void select(Chip &chip, bool on) {
        if (chip.isSelected() != on) {
            chip.setSelected(on);
        }
    }
};

QuickAgentPanel::QuickAgentPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}

QuickAgentPanel::~QuickAgentPanel() = default;

void QuickAgentPanel::openWithPrompt(const std::string &initialPrompt) {
    impl_->open(initialPrompt);
}

void QuickAgentPanel::hide() {
    impl_->hide();
}

void QuickAgentPanel::setAppearance(bool lightMode) {
    impl_->surface.setAppearance(lightMode);
}

void QuickAgentPanel::setVisible(bool visible) {
    visible ? impl_->open({}) : impl_->hide();
}

bool QuickAgentPanel::isVisible() const {
    return impl_->surface.isOpen();
}

void QuickAgentPanel::shutdown() {
    impl_->disconnect();
}

QuickAgentPanel::Snapshot QuickAgentPanel::snapshot() const {
    Snapshot result;
    const auto &panel = *impl_;
    result.visible = panel.surface.isOpen();
    result.onScreen = panel.surface.isOnScreen();
    result.online = panel.online();
    result.deep = panel.deep;
    result.expanded = panel.isExpanded();
    result.engine = panel.engine;
    result.taskId = panel.taskId;
    result.notice = panel.notice;
    result.window = panel.flags.window;
    result.selection = panel.flags.selection;
    result.clipboard = panel.flags.clipboard;
    result.screenshot = panel.flags.screenshot;
    if (panel.surface.isBuilt()) {
        result.text = panel.field->text();
        result.preedit = panel.field->preedit();
        result.answer = panel.transcript->text();
        result.activity = panel.task() ? agent::activity(*panel.task()) : "";
        result.presents = panel.surface.host()->surface().stats().presents;
    }
    return result;
}

} // namespace os_shell
