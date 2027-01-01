#include "os_shell/agent/quick_agent_panel.hpp"

#include "os_shell/compact.hpp"
#include "panel_surface.hpp"
#include "transcript_view.hpp"

#include <xkbcommon/xkbcommon-keysyms.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace os_shell {
using namespace agent;
using namespace uiui;
using Style = ButtonConfiguration::Style;

namespace {
constexpr double kWidth = 348, kIn = kWidth - 2 * kPad;
constexpr double kAnswered = 430, kTallest = 550; // with an answer on it, and at most
constexpr double kPage = 56;                      // where what scrolls begins
constexpr double kRow = 36;
constexpr double kEngine = 64;
// From the middle of the screen: over the bar's agent button, next to where the Start menu ends.
constexpr int kFromMiddle = 94;

struct Source {
    const char *title;
    const char *icon;
    bool ContextFlags::*value;
};

constexpr std::array sources{
    Source{"현재 창", "macwindow", &ContextFlags::window},
    Source{"선택한 내용", "textformat", &ContextFlags::selection},
    Source{"클립보드", "doc.on.clipboard", &ContextFlags::clipboard},
    Source{"화면", "display", &ContextFlags::screenshot},
};
} // namespace

struct QuickAgentPanel::Impl final : PanelSurface {
    explicit Impl(ShellContext &context) : PanelSurface(context) {}
    Snapshot snapshot() const;

    ContextFlags context;
    std::string engine;
    bool deep = false, restore = false, engineChosen = false;
    bool choosing = false; // what goes along and who answers, in place of the conversation
    std::vector<std::string> engineIds;
    // What went along with the question on screen. Turning a source on sends nothing by itself.
    std::string sent, sentWith;

    std::shared_ptr<Segments> lanes, engines;
    ButtonPtr blank, add, copy, openHub;
    std::shared_ptr<TranscriptView> page;
    LabelPtr question, source, status;
    ViewPtr options;
    LabelPtr windowName, engineTitle;
    std::array<std::shared_ptr<Switch>, sources.size()> switches;

    void open(const std::string &initial) {
        const auto output = outputSize();
        const int tallest = std::max(320, std::min(int(kTallest), output.height - kAboveBar - kEdge));
        const int left = std::max(kEdge, std::min(output.width / 2 + kFromMiddle, output.width - int(kWidth) - kEdge));
        if (!prepare(wayland::panels::quickAgent({int(kWidth), tallest}), left)) return;
        if (!visible() || !initial.empty()) {
            if (!restore || !initial.empty()) taskId.clear();
            choosing = false;
            if (!initial.empty() || !restore) setDraft(initial);
        }
        show();
    }

    void closing() override { restore = asking || (task() && task()->running()); }

    void teardown() override {
        lanes.reset();
        engines.reset();
        blank.reset();
        add.reset();
        copy.reset();
        openHub.reset();
        page.reset();
        question.reset();
        source.reset();
        status.reset();
        options.reset();
        windowName.reset();
        engineTitle.reset();
        switches = {};
        engineIds.clear();
    }

    void build() override {
        lanes = place(sheet, Segments::create([this](size_t index) {
            deep = index == 1;
            refresh();
        }), {kPad, kTop, 132, kControl});
        lanes->setTitles({"빠르게", "깊게"});
        lanes->setSelectedSegmentIndex(0);
        blank = place(sheet, makeButton(Style::Gray, {}, "square.and.pencil", kControl, [this] { newQuestion(); }),
                      {kWidth - kPad - kControl, kTop, kControl, kControl});
        add = place(sheet, makeButton(Style::Gray, {}, "plus", kComposer, [this] { choose(!choosing); }));

        page = TranscriptView::create();
        sheet->addSubview(page->view());
        question = place(page->header(), makeLabel(font(16, FontWeight::Semibold)));
        question->setNumberOfLines(3);
        source = place(page->header(), makeLabel(font(11.5), ink::sub()));
        copy = place(page->footer(), makeButton(Style::Gray, "복사", {}, kAction, [this] { copyAnswer(); }), {0, 0, 62, kAction});
        openHub = place(page->footer(), makeButton(Style::Gray, "작업에서 열기", {}, kAction, [this] { goToHub(); }));
        page->footer()->addSubview(spinner);
        spinner->setFrame({0, (kAction - 20) / 2, 20, 20});
        status = place(page->footer(), makeLabel(font(11.5), ink::sub()), {28, (kAction - 16) / 2, kIn - 104 - 34, 16});
        buildOptions();
    }

    void buildOptions() {
        options = place(sheet, std::make_shared<View>(), {kPad, kPage + 10, kIn, 0});
        place(options, makeLabel(font(12.5, FontWeight::Semibold), ink::primary(), "함께 보내기"), {0, 0, kIn, 18});
        double y = kHeading;
        for (size_t i = 0; i < sources.size(); ++i, y += kRow) {
            const auto icon = place(options, makeIcon(sources[i].icon, 14));
            placeIcon(icon, {0, y, 20, kRow});
            const auto name = place(options, makeLabel(font(12.5), ink::primary(), sources[i].title),
                                    {28, y + (kRow - 18) / 2, kIn - 28 - CompactSwitch::kWidth - 12, 18});
            if (i == 0) windowName = name;
            switches[i] = place(options, makeSwitch([this, i](bool on) {
                context.*sources[i].value = on;
                refresh();
            }), CompactSwitch::frame(kIn, y + kRow / 2));
        }
        engineTitle = place(options, makeLabel(font(12.5, FontWeight::Semibold), ink::primary(), "엔진"), {0, y + 15, 50, 18});
        engines = place(options, Segments::create([this](size_t index) {
            if (index >= engineIds.size()) return;
            engine = engineIds[index];
            engineChosen = true;
            refresh();
        }), {0, kOptions - kControl, 0, kControl});
    }
    static constexpr double kHeading = 24, kOptions = kHeading + kRow * sources.size() + 10 + kControl;

    void choose(bool open) {
        choosing = open;
        refresh();
    }

    void syncEngines() {
        std::vector<std::string> ids;
        if (service) {
            const auto &available = service->status().availableEngines;
            for (const std::string id : {"claude", "codex", "agy"}) {
                if (service->config()["engines"].contains(id) || std::ranges::find(available, id) != available.end())
                    ids.push_back(id);
            }
            for (const auto &id : available)
                if (std::ranges::find(ids, id) == ids.end()) ids.push_back(id);
            if (!engineChosen && !service->status().defaultEngine.empty()) engine = service->status().defaultEngine;
        }
        if (ids.empty() && !engine.empty()) ids = {engine};
        if (!ids.empty() && std::ranges::find(ids, engine) == ids.end()) engine = ids.front();
        if (ids != engineIds) {
            engineIds = std::move(ids);
            std::vector<std::string> names;
            for (const auto &id : engineIds) names.push_back(engineName(id));
            const double wide = std::min(kIn - 50, kEngine * double(names.size()));
            engines->setFrame({kIn - wide, kOptions - kControl, wide, kControl});
            engines->setTitles(names);
        }
        const bool several = engineIds.size() > 1;
        engines->setHidden(!several);
        engineTitle->setHidden(!several);
        const auto at = std::ranges::find(engineIds, engine);
        if (several && at != engineIds.end() && engines->selectedSegmentIndex() != size_t(at - engineIds.begin()))
            engines->setSelectedSegmentIndex(size_t(at - engineIds.begin()));
    }

    // "현재 창: kitty"
    std::string currentWindow() const {
        const auto *window = ctx.services.hypr ? ctx.services.hypr->activeWindow() : nullptr;
        if (!window) return "현재 창";
        std::string name = window->appClass;
        if (ctx.services.apps)
            if (const auto *app = ctx.services.apps->forWindowClass(window->appClass)) name = app->name;
        return "현재 창: " + oneLine(name.empty() ? window->title : name);
    }

    std::string shared() const {
        std::string names;
        for (const auto &source : sources) {
            if (!(context.*source.value)) continue;
            names += (names.empty() ? "" : ", ") + (source.value == &ContextFlags::window ? currentWindow() : source.title);
        }
        return names;
    }

    void newQuestion() {
        taskId.clear();
        restore = choosing = false;
        clearNotice();
        setDraft({});
        refresh();
    }

    void goToHub() {
        if (ctx.actions.openAgentHub)
            transfer([action = ctx.actions.openAgentHub, id = taskId] { action(id); });
    }

    void submit() override {
        const auto text = field->displayText();
        if (os_services::trim(text).empty()) return;
        choosing = false;
        if (online()) {
            sentWith = shared();
            sent = text;
        }
        ask(makeAsk(text, engine, deep, followUpSession(task(), engine), context));
        refresh();
    }

    bool key(const wayland::KeyInput &event) override {
        if (event.keysym == XKB_KEY_Escape && choosing && field->preedit().empty()) {
            choose(false);
            return true;
        }
        if (!choosing && task() && (event.keysym == XKB_KEY_Page_Up || event.keysym == XKB_KEY_Page_Down)) {
            page->page(event.keysym == XKB_KEY_Page_Down ? 1 : -1);
            return true;
        }
        return false;
    }

    // One sentence, and only while something is wrong.
    std::string trouble(bool copyShown) const {
        if (!notice.empty()) return copied() && copyShown ? "" : notice;
        if (!online()) return "에이전트에 연결하고 있습니다";
        return service->status().configError;
    }

    double layoutHeader(const std::string &title, const std::string &about) {
        question->setText(title);
        source->setText(about);
        const double height = std::max(21., heightOf(question, kIn));
        question->setFrame({0, 0, kIn, height});
        source->setFrame({0, height + 2, kIn, 16});
        return height + (about.empty() ? 0 : 18);
    }

    double layoutFooter(const os_services::AgentTask *current) {
        const bool running = current && current->running();
        const bool copies = current && !running && !answerText(*current).empty();
        page->footer()->setHidden(!current);
        copy->setHidden(!copies);
        setTitle(copy, copied() ? "복사됨" : "복사");
        status->setHidden(!running);
        if (running) status->setText(progress(*current, wallClockMs()));
        openHub->setFrame({running ? kIn - 104 : copies ? 70 : 0, 0, 104, kAction});
        setBusy(spinner, running && !choosing && visible());
        return current ? kAction : 0;
    }

    void layoutOptions() {
        windowName->setText(currentWindow());
        for (size_t i = 0; i < sources.size(); ++i) {
            const bool on = context.*sources[i].value;
            if (switches[i]->isOn() != on) switches[i]->setOn(on);
        }
    }

    void refresh() override {
        syncEngines();
        const auto *current = task();
        const bool changed = options->isHidden() == choosing || page->view()->isHidden() != choosing;
        if (options->isHidden() == choosing) setIcon(add, choosing ? "xmark" : "plus", kComposer);
        options->setHidden(!choosing);
        page->view()->setHidden(choosing);
        const size_t lane = deep ? 1 : 0;
        if (lanes->selectedSegmentIndex() != lane) lanes->setSelectedSegmentIndex(lane);
        setHint(current ? "이어서 질문하세요" : "질문을 입력하세요");

        std::string text;
        TranscriptView::Heights around;
        if (current) {
            const auto prompt = oneLine(current->prompt);
            const bool ours = !sentWith.empty() && oneLine(sent) == prompt;
            around.header = layoutHeader(prompt, ours ? sentWith : taskDetail(*current, wallClockMs()));
            text = answerText(*current);
            if (!current->error.empty()) text += (text.empty() ? "" : "\n\n") + current->error;
            if (text.empty() && !current->running())
                text = current->status == "cancelled" ? "작업을 멈췄습니다." : "응답이 비어 있습니다.";
        } else {
            around.header = layoutHeader("무엇을 도와드릴까요?", shared());
        }
        around.footer = layoutFooter(current);
        if (choosing) layoutOptions();

        const auto message = trouble(!choosing && !copy->isHidden());
        const double foot = kPad + kComposer;
        const double extra = message.empty() ? 0 : 26;
        const auto fill = [&](double height) {
            page->present(taskId, text, {kPad, kPage, kIn, height - kPage - extra - 10 - foot}, around);
        };
        // What is needed is known once the text is measured.
        if (page->view()->bounds().size.width < 1) fill(maxHeight);
        double height = 0;
        for (int pass = 0; pass < 2; ++pass) {
            height = kPage + (choosing ? 10 + kOptions + 10 : page->contentHeight()) + 10 + extra + foot;
            if (current) height = std::max(height, kAnswered);
            height = std::min(maxHeight, std::ceil(height));
            fill(height);
        }
        options->setFrame({kPad, kPage + 10, kIn, kOptions});
        const double y = height - foot;
        placeNotice(message, kPad, y - 10, kIn);
        add->setFrame({kPad, y, kComposer, kComposer});
        placeComposer(kPad + kComposer + kEdge, y, kIn - kComposer - kEdge);
        resizeSheet(height, changed);
    }
};

QuickAgentPanel::QuickAgentPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
QuickAgentPanel::~QuickAgentPanel() { shutdown(); }
void QuickAgentPanel::openWithPrompt(const std::string &prompt) { impl_->open(prompt); }
void QuickAgentPanel::setAppearance(bool light) { impl_->setAppearance(light); }
void QuickAgentPanel::setVisible(bool visible) { if (visible) openWithPrompt(); else hide(); }
bool QuickAgentPanel::isVisible() const { return impl_->visible(); }
void QuickAgentPanel::hide() { impl_->hide(); }
void QuickAgentPanel::shutdown() { impl_->shutdown(); }

QuickAgentPanel::Snapshot QuickAgentPanel::snapshot() const { return impl_->snapshot(); }

QuickAgentPanel::Snapshot QuickAgentPanel::Impl::snapshot() const {
    const auto &q = *this;
    const auto *current = q.taskId.empty() || !q.service ? nullptr : q.service->task(q.taskId);
    return {.visible = q.visible(), .onScreen = q.onScreen(), .online = q.service && q.service->online(),
            .deep = q.deep, .expanded = current != nullptr,
            .text = q.field ? q.field->text() : "", .preedit = q.field ? q.field->preedit() : "",
            .engine = q.engine, .taskId = q.taskId, .answer = current ? answerText(*current) : "",
            .activity = current ? activity(*current) : "", .notice = q.notice,
            .window = q.context.window, .selection = q.context.selection, .clipboard = q.context.clipboard,
            .screenshot = q.context.screenshot, .presents = q.presents()};
}

} // namespace os_shell
