#include "os_shell/agent/agent_hub_panel.hpp"

#include "panel_surface.hpp"
#include "rgba_image.hpp"
#include "task_rail.hpp"
#include "tool_list.hpp"
#include "transcript_view.hpp"
#include "UiUi/Views/PageControl/PageControl.h"

#include <xkbcommon/xkbcommon-keysyms.h>
#include <algorithm>
#include <cmath>
#include <utility>

namespace os_shell {
using namespace agent;
using namespace uiui;
using Style = ButtonConfiguration::Style;
using os_services::AgentTask;

namespace {
constexpr int kWidest = 960, kTallest = 600;
constexpr double kRail = 200;  // of its writing; the chosen row's pill reaches 12 further
constexpr double kColumn = 34; // from the list to what is beside it
constexpr double kSpace = 320; // of an Agent Space's picture
constexpr double kBetween = 28;
constexpr double kPage = 56;   // where the columns begin below their titles
constexpr double kWindowRow = 36;
constexpr double kRound = 14;  // of the picture, matching window corners
} // namespace

struct AgentHubPanel::Impl final : PanelSurface {
    explicit Impl(ShellContext &context)
        : PanelSurface(context), hypr(context.services.hypr), capture(context.services.screencopy), gate(capture) {}

    os_services::HyprlandService *hypr;
    os_services::ScreencopyService *capture;
    PreviewGate gate;
    uint64_t previewFrames = 0;
    int space = 0;
    std::vector<int> spaces;
    std::vector<std::pair<std::string, std::string>> windows;
    double aspect = 1.6;

    std::shared_ptr<TaskRail> rail;
    std::unique_ptr<ToolList> log;
    std::shared_ptr<TranscriptView> page;
    LabelPtr question, about, status, spaceName, previewStatus;
    ButtonPtr ask_, close, copy, jump;
    ViewPtr spaceView;
    std::shared_ptr<ImageView> image;
    std::shared_ptr<PageControl> pages;
    std::shared_ptr<ScrollView> windowList;

    const std::vector<AgentTask> &tasks() const {
        static const std::vector<AgentTask> empty;
        return service ? service->tasks() : empty;
    }

    void open(const std::string &wanted) {
        const auto output = outputSize();
        if (!prepare(wayland::panels::agentHub({std::min(kWidest, output.width - 2 * kEdge),
                                                std::min(kTallest, output.height - kAboveBar - kEdge)})))
            return;
        taskId = selectTask(tasks(), wanted, taskId);
        show();
    }

    void opened() override {
        if (hypr) observe(hypr->changed, [this] {
            const bool had = space;
            updateSpace();
            if (had != bool(space)) refresh(); // the conversation makes room, or takes it back
        });
        if (!capture) return;
        observe(capture->previewFrame, [this](const auto &frame) {
            if (!gate.space()) return;
            if (auto picture = imageFromRgba(frame, 1.5)) {
                if (const double shape = double(frame->width) / std::max(1, frame->height); std::abs(shape - aspect) > .01) {
                    aspect = shape;
                    layoutSpace();
                }
                image->setImage(std::move(picture));
                previewStatus->setHidden(true);
                ++previewFrames;
            }
        });
        observe(capture->previewFailed, [this](const auto &) {
            gate.failed();
            image->setImage(nullptr);
            previewStatus->setText("이 공간의 화면을 가져오지 못했습니다");
            previewStatus->setHidden(false);
        });
    }

    void closing() override {
        gate.close();
        if (image) image->setImage(nullptr);
        if (previewStatus) previewStatus->setHidden(false);
        if (rail) rail->rest();
        for (const auto &row : windowRows) row->removeFromSuperview();
        windowRows.clear();
        windows.clear();
    }

    void teardown() override {
        rail.reset();
        log.reset();
        page.reset();
        question.reset();
        about.reset();
        status.reset();
        spaceName.reset();
        previewStatus.reset();
        ask_.reset();
        close.reset();
        copy.reset();
        jump.reset();
        spaceView.reset();
        image.reset();
        pages.reset();
        windowList.reset();
        windowRows.clear();
        windows.clear();
        spaces.clear();
        space = 0;
    }

    // ---- Building ----

    void build() override {
        place(sheet, makeLabel(font(16, FontWeight::Semibold), ink::primary(), "작업"), {kPad, kTop + 3, 120, 21});
        ask_ = place(sheet, makeButton(Style::Gray, {}, "square.and.pencil", kControl, [this] { newQuestion(); }),
                     {kPad + kRail - kControl, kTop, kControl, kControl});
        rail = TaskRail::create(kRail + 2 * (12 + kBleed), [this](const auto &id) { choose(id); });
        sheet->addSubview(rail->view());

        question = place(sheet, makeLabel(font(16, FontWeight::Semibold)));
        question->setNumberOfLines(2);
        about = place(sheet, makeLabel(font(11.5), ink::sub()));
        close = place(sheet, makeButton(Style::Gray, {}, "xmark", kControl, [this] { hide(); }));
        page = TranscriptView::create();
        sheet->addSubview(page->view());
        log = std::make_unique<ToolList>([this] { refresh(); });
        page->header()->addSubview(log->view());
        copy = place(page->footer(), makeButton(Style::Gray, "복사", {}, kAction, [this] { copyAnswer(); }), {0, 0, 62, kAction});
        page->footer()->addSubview(spinner);
        spinner->setFrame({0, (kAction - 20) / 2, 20, 20});
        status = place(page->footer(), makeLabel(font(11.5), ink::sub()));
        buildSpace();
    }

    void buildSpace() {
        spaceView = place(sheet, std::make_shared<View>());
        spaceName = place(spaceView, makeLabel(font(16, FontWeight::Semibold)));
        pages = place(spaceView, std::make_shared<PageControl>());
        pages->setBackgroundStyle(PageControlBackgroundStyle::Minimal);
        pages->setHidesForSinglePage(true);
        pages->setPageIndicatorTintColor(ink::part().withAlphaComponent(.25f));
        pages->setCurrentPageIndicatorTintColor(ink::primary());
        pages->addAction([this](const auto &) {
            const auto index = size_t(pages->currentPage());
            if (index >= spaces.size()) return;
            space = spaces[index];
            updateSpace();
        }, ControlEvent::ValueChanged);
        previewStatus = place(spaceView, makeLabel(font(11.5), ink::sub()));
        image = place(spaceView, std::make_shared<ImageView>());
        image->setContentGravity(ipr::ContentGravity::ResizeAspect);
        image->layer()->setCornerRadius(kRound);
        image->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
        image->setClipsToBounds(true);
        windowList = place(spaceView, makeScroll());
        jump = place(spaceView, makeButton(Style::Gray, "이 공간으로 이동", {}, kAction, [this] {
            if (hypr && space && hypr->focusWorkspace(space)) hide();
        }));
    }

    // ---- Spaces ----

    void updateSpace() {
        spaces = hypr ? occupiedSpaces(hypr->windows()) : std::vector<int>{};
        space = chooseSpace(spaces, space);
        if (gate.update(visible(), space)) {
            image->setImage(nullptr);
            previewStatus->setText("화면을 불러오고 있습니다");
            previewStatus->setHidden(false);
        }
        spaceView->setHidden(!space);
        if (!space) return;
        spaceName->setText("작업 공간 " + std::to_string(space));
        pages->setNumberOfPages(int(spaces.size()));
        pages->setCurrentPage(int(std::ranges::find(spaces, space) - spaces.begin()));

        std::vector<std::pair<std::string, std::string>> next;
        for (const auto *window : hypr->windowsOn(space))
            next.emplace_back(window->address, oneLine(window->title.empty() ? window->appClass : window->title));
        if (next != windows) {
            windows = std::move(next);
            listWindows();
        }
        layoutSpace();
    }

    void listWindows() {
        for (const auto &row : windowRows) row->removeFromSuperview();
        windowRows.clear();
        for (const auto &[address, caption] : windows) {
            const auto row = place(windowList, std::make_shared<View>(),
                                   {kBleed, kWindowRow * double(windowRows.size()), kSpace, kWindowRow});
            const auto icon = place(row, makeIcon("macwindow", 14));
            placeIcon(icon, {0, 0, 20, kWindowRow});
            place(row, makeLabel(font(12.5), ink::primary(), caption), {28, 9, kSpace - 28 - 72 - 12, 18});
            place(row, makeButton(Style::Gray, "가져오기", {}, 28, [this, id = address] {
                if (hypr && hypr->bringToCurrentSpace(id)) hide();
            }), {kSpace - 72, 4, 72, 28});
            windowRows.push_back(row);
        }
        windowList->setContentSize({kSpace + 2 * kBleed, kWindowRow * double(windows.size())});
        windowList->setContentOffset({0, 0});
    }
    std::vector<ViewPtr> windowRows;

    // The picture, the windows that are in it, and the way there.
    void layoutSpace() {
        spaceView->setFrame({kPad + kRail + kColumn, 0, kSpace, maxHeight});
        spaceName->setFrame({0, kTop + 3, 180, 21});
        const auto dots = pages->sizeForNumberOfPages(int(spaces.size()));
        pages->setFrame({kSpace - dots.width, kTop + (kControl - dots.height) / 2, dots.width, dots.height});
        const double tall = std::min(std::round(kSpace / aspect), maxHeight - kPage - 170);
        image->setFrame({0, kPage, std::min(kSpace, std::round(tall * aspect)), tall});
        previewStatus->setFrame({0, kPage, kSpace, 16});
        const double y = kPage + tall + 10;
        const double room = maxHeight - y - 10 - kAction - kPad;
        const double rows = std::min(kWindowRow * double(windows.size()), std::max(kWindowRow, room));
        windowList->setFrame({-kBleed, y, kSpace + 2 * kBleed, rows});
        jump->setFrame({0, y + rows + 10, 122, kAction});
    }

    // ---- Tasks ----

    void choose(const std::string &id) {
        if (id == taskId) return;
        clearNotice();
        taskId = id;
        update();
    }

    void newQuestion() {
        if (ctx.actions.openQuickAgent)
            transfer([action = ctx.actions.openQuickAgent] { action({}); });
    }

    void submit() override {
        const auto *selected = task();
        const auto with = selected ? selected->engine : std::string{};
        if (os_services::trim(field->displayText()).empty()) return;
        ask(makeAsk(field->displayText(), with, selected && selected->lane == "deep", followUpSession(selected, with),
                    {false, false, false, false}));
    }

    bool key(const wayland::KeyInput &event) override {
        switch (event.keysym) {
            case XKB_KEY_Up:
            case XKB_KEY_Down:
                if (!field->preedit().empty()) return false;
                choose(stepTask(tasks(), taskId, event.keysym == XKB_KEY_Down ? 1 : -1));
                return true;
            case XKB_KEY_Page_Up:
            case XKB_KEY_Page_Down:
                page->page(event.keysym == XKB_KEY_Page_Down ? 1 : -1);
                return true;
            case XKB_KEY_n:
            case XKB_KEY_N:
                if (!(event.modifiers & wayland::ModifierControl)) return false;
                newQuestion();
                return true;
        }
        return false;
    }

    void refresh() override {
        resizeSheet(maxHeight);
        taskId = selectTask(tasks(), {}, taskId);
        const double listed = maxHeight - (kPage - 2) - 16;
        rail->setFrame({kPad - 12 - kBleed, kPage - 2, kRail + 2 * (12 + kBleed), listed});
        rail->present(tasks(), taskId, visible());
        updateSpace();

        const auto *current = task();
        const bool running = current && current->running();
        const double x = kPad + kRail + kColumn + (space ? kSpace + kBetween : 0);
        const double wide = width - kPad - x;
        close->setFrame({width - kPad - kControl, kTop, kControl, kControl});
        setHint(current ? "이어서 질문하세요" : "질문을 입력하세요");
        question->setText(current ? oneLine(current->prompt) : "아직 진행한 작업이 없습니다");
        const double title = std::max(21., heightOf(question, wide - kControl - 14));
        question->setFrame({x, kTop + 3, wide - kControl - 14, title});
        about->setText(current ? taskDetail(*current, wallClockMs()) : "");
        about->setFrame({x, kTop + 5 + title, wide - kControl - 14, 16});

        const double composer = maxHeight - kPad - kComposer;
        placeComposer(x, composer, wide);
        const bool copies = current && !running && !answerText(*current).empty();
        const auto message = !notice.empty() ? copied() && copies ? "" : notice
                             : online() ? "" : "에이전트에 연결하고 있습니다";
        const double extra = placeNotice(message, x, composer - 10, wide);

        page->view()->setHidden(!current);
        setBusy(spinner, running && visible());
        if (!current) return;
        copy->setHidden(!copies);
        setTitle(copy, copied() ? "복사됨" : "복사");
        status->setHidden(!running);
        if (running) status->setText(progress(*current, wallClockMs()));
        status->setFrame({28, (kAction - 16) / 2, wide - 28, 16});

        std::string text = answerText(*current);
        if (!current->error.empty()) text += (text.empty() ? "" : "\n\n") + current->error;
        if (text.empty() && !running)
            text = current->status == "cancelled" ? "작업을 멈췄습니다." : "응답이 비어 있습니다.";
        const double tools = log->present(*current, std::min(wide, 540.));
        log->view()->setFrame({0, 0, wide, tools});
        const double top = kTop + 5 + title + 16 + 5;
        page->present(taskId, text, {x, top, wide, composer - 10 - extra - top},
                      {.header = tools, .footer = running || copies ? kAction : 0});
        page->footer()->setHidden(!running && !copies);
    }

    Snapshot snapshot() const {
        return {.visible = visible(), .onScreen = onScreen(), .taskId = taskId,
                .answer = task() ? answerText(*task()) : "", .text = field ? field->text() : "",
                .preedit = field ? field->preedit() : "", .spaces = spaces,
                .previewSpace = gate.space(), .previewFrames = previewFrames, .rows = tasks().size(),
                .presents = presents()};
    }
};

AgentHubPanel::AgentHubPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
AgentHubPanel::~AgentHubPanel() { shutdown(); }
void AgentHubPanel::openTask(const std::string &id) { impl_->open(id); }
void AgentHubPanel::setAppearance(bool light) { impl_->setAppearance(light); }
void AgentHubPanel::setVisible(bool visible) { if (visible) openTask(); else hide(); }
bool AgentHubPanel::isVisible() const { return impl_->visible(); }
void AgentHubPanel::hide() { impl_->hide(); }
void AgentHubPanel::shutdown() { impl_->shutdown(); }
AgentHubPanel::Snapshot AgentHubPanel::snapshot() const { return impl_->snapshot(); }

} // namespace os_shell
