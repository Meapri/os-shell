#include "os_shell/agent/agent_hub_panel.hpp"

#include "panel_surface.hpp"
#include "rgba_image.hpp"
#include "task_rail.hpp"
#include "tool_list.hpp"
#include "transcript_view.hpp"
#include "UiUi/Controllers/SplitViewController/SplitViewController.h"
#include "UiUi/Menus/Action/Action.h"
#include "UiUi/Menus/Menu/Menu.h"
#include "UiUi/Views/NavigationBar/NavigationBar.h"
#include "UiUi/Views/NavigationItem/NavigationItem.h"
#include "UiUi/Views/PageControl/PageControl.h"

#include <xkbcommon/xkbcommon-keysyms.h>
#include <algorithm>
#include <cmath>
#include <utility>

namespace os_shell {
using namespace agent;
using namespace uiui;
using os_services::AgentTask;

namespace {
constexpr double kEdge = 24, kText = 56; // of the list
constexpr double kMargin = 32;           // of the page beside it
constexpr double kTop = 6;               // above the navigation bars
constexpr double kBar = 54;
constexpr double kTabsWidth = 274, kTabs = 62;
constexpr double kEditor = 56;
constexpr double kWindowRow = 40;

enum Tab : size_t { Answer, Tools, Space };

// A navigation bar centers its title view. This one takes the bar's whole width and puts what is in it where
// the column below begins and ends.
class BarStrip final : public View {
    public:
    std::shared_ptr<View> leading;
    std::shared_ptr<InkButton> trailing;
    double left = 0, right = 0; // in the panel
    ipr::Size sizeThatFits(ipr::Size size) const override { return {std::min(size.width, 2000.), 44}; }

    double room() const { return right - left - (trailing && !trailing->isHidden() ? trailing->fittingWidth() + 4 : 0); }

    protected:
    void layoutSubviews() override {
        const auto window = this->window();
        const auto origin = window ? convertPointToView({0, 0}, window) : std::nullopt;
        const double x = origin ? origin->x - inset : 0;
        const double height = bounds().size.height;
        leading->setFrame({left - x, 0, room(), height});
        if (!trailing) return;
        const double width = trailing->fittingWidth();
        trailing->setFrame({right + InkButton::kInset - width - x, (height - 40) / 2, width, 40});
    }

    public:
    double inset = 0; // of the panel in its window
};

std::string laneName(const AgentTask &task) {
    return engineName(task.engine) + (task.lane == "deep" ? " · 깊이 생각하기" : "");
}
} // namespace

struct AgentHubPanel::Impl final : PanelSurface {
    explicit Impl(ShellContext &context)
        : PanelSurface(context, {.radius = 36, .fieldSize = 15, .enter = .2, .leave = .14, .travel = 8}),
          hypr(context.services.hypr), capture(context.services.screencopy), gate(capture) {}

    os_services::HyprlandService *hypr;
    os_services::ScreencopyService *capture;
    PreviewGate gate;
    uint64_t previewFrames = 0;
    int space = 0;
    std::vector<int> spaces;
    std::vector<std::pair<std::string, std::string>> windows;
    Tab tab = Answer;

    std::shared_ptr<SplitViewController> split;
    std::shared_ptr<TaskRail> rail;
    std::shared_ptr<BarStrip> railBar, pageBar;
    TextPtr title, question, status, engine, emptyTitle, previewStatus, spaceName;
    IconPtr state;
    ButtonPtr copy, ask_, start, jump;
    std::shared_ptr<TabBar> tabs;
    std::shared_ptr<TranscriptView> transcript;
    std::shared_ptr<ToolList> log;
    ViewPtr page, head, body, editor, spaceView;
    std::shared_ptr<ImageView> image;
    std::shared_ptr<PageControl> pages;
    std::shared_ptr<ScrollView> windowList;
    double pageX = 0, pageWidth = 0, editorY = 0;
    ipr::Rect bodyFrame;
    double aspect = 1.6;

    const std::vector<AgentTask> &tasks() const {
        static const std::vector<AgentTask> empty;
        return service ? service->tasks() : empty;
    }

    void open(const std::string &wanted) {
        const auto output = outputSize();
        if (!prepare(wayland::panels::agentHub({std::min(1000, output.width - 64), std::min(648, output.height - 64 - 48)})))
            return;
        taskId = selectTask(tasks(), wanted, taskId);
        if (!visible() || !wanted.empty()) selectTab(Answer);
        show();
    }

    void opened() override {
        if (hypr) observe(hypr->changed, [this] { updateSpace(); });
        if (capture) {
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
        updateSpace();
    }

    void closing() override {
        gate.close();
        image->setImage(nullptr);
        previewStatus->setHidden(false);
        // Drops a selection that is still sliding, and the lens over it.
        if (tabs->selectedIndex()) tabs->setSelectedIndex(tab, false);
    }

    // ---- Building ----

    void build() override {
        split = std::make_shared<SplitViewController>();
        auto primary = std::make_shared<ViewController>();
        auto secondary = std::make_shared<ViewController>();
        // The columns' own views, before the split view loads them.
        rail = TaskRail::create(320, {[this](const auto &id) { choose(id); }, [this](const auto &id) { return menuFor(id); }});
        primary->setView(rail->view());
        page = std::make_shared<View>();
        secondary->setView(page);
        split->setViewController(primary, SplitViewController::Column::Primary);
        split->setViewController(secondary, SplitViewController::Column::Secondary);
        root->addChild(split);
        split->view()->setBackgroundColor(Color::clear());
        place(sheet, split->view(), {0, kTop, width, maxHeight - kTop});
        split->didMoveToParent(root);
        const double column = split->primaryColumnWidth();
        pageX = column + kMargin;
        pageWidth = width - pageX - kMargin;
        for (const auto side : {SplitViewController::Column::Primary, SplitViewController::Column::Secondary})
            split->navigationController(side)->view()->setBackgroundColor(Color::clear());

        ask_ = InkButton::create({.title = "질문하기", .color = ink::point(), .size = 15}, [this] { newQuestion(); });
        railBar = strip(InkText::create(font(24, FontWeight::Semibold), ink::primary(), "작업"), ask_, kEdge, column - kEdge);
        primary->navigationItem()->setTitleView(railBar);

        title = InkText::create(font(24, FontWeight::Semibold), ink::primary());
        auto close = InkButton::create({.icon = "xmark", .iconSize = 16}, [this] { hide(); });
        pageBar = strip(title, close, pageX, pageX + pageWidth);
        secondary->navigationItem()->setTitleView(pageBar);
        buildPage();
        buildSpace();
    }

    std::shared_ptr<BarStrip> strip(TextPtr leading, ButtonPtr trailing, double left, double right) {
        auto bar = std::make_shared<BarStrip>();
        bar->addSubview(leading);
        bar->addSubview(trailing);
        bar->leading = std::move(leading);
        bar->trailing = std::move(trailing);
        bar->left = left;
        bar->right = right;
        bar->inset = 12;
        return bar;
    }

    void buildPage() {
        question = place(page, InkText::create(font(15, FontWeight::Regular), ink::primary()), {});
        question->setNumberOfLines(3);
        head = place(page, std::make_shared<View>(), {pageX, kBar, pageWidth, kTabs});
        state = place(head, InkIcon::create({}, 16, ink::primary()), {0, 9, 20, 20});
        place(head, spinner, {0, 9, 20, 20});
        status = place(head, InkText::create(font(15), ink::primary()), {});
        engine = place(head, InkText::create(font(14), ink::sub()), {});
        copy = place(head, InkButton::create({.title = "복사", .color = ink::point()}, [this] { copyAnswer(); }), {});
        tabs = place(head, std::make_shared<TabBar>(), {pageWidth - kTabsWidth, 0, kTabsWidth, kTabs});
        tabs->setTintColor(ink::point());
        tabs->setItems({tabItem("answer", "doc.text", "답변"), tabItem("tools", "terminal", "도구"), tabItem("space", "display", "공간")});
        tabs->setSelectedIndex(Answer);
        tabs->setSelectionChanged([this](const auto &, size_t index) {
            tab = Tab(index);
            update();
        });
        body = place(page, std::make_shared<View>(), {});
        transcript = TranscriptView::create();
        body->addSubview(transcript->view());
        log = ToolList::create();
        body->addSubview(log->view());

        editorY = maxHeight - kTop - kEdge + 8 - kEditor;
        editor = place(page, std::make_shared<View>(), {pageX, editorY, pageWidth, kEditor});
        place(editor, makeFill(ink::divider()), {0, 0, pageWidth, 2. / 3});
        placeEditor(editor, {0, 2, pageWidth, kEditor - 2});

        emptyTitle = place(page, InkText::create(font(24, FontWeight::Semibold), ink::primary(), "아직 진행한 작업이 없습니다"),
                           {pageX, 210, pageWidth, 32});
        start = place(page, InkButton::create({.title = "질문하기", .size = 15, .strong = true, .solid = true},
                                              [this] { newQuestion(); }), {pageX, 262, 108, 44});
    }

    void buildSpace() {
        spaceView = place(body, std::make_shared<View>(), {});
        image = place(spaceView, std::make_shared<ImageView>(), {});
        image->setContentGravity(ipr::ContentGravity::ResizeAspect);
        image->layer()->setCornerRadius(16);
        image->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
        image->setClipsToBounds(true);
        previewStatus = place(spaceView, InkText::create(font(15), ink::primary()), {});
        spaceName = place(spaceView, InkText::create(font(16, FontWeight::Semibold), ink::primary()), {});
        pages = place(spaceView, std::make_shared<PageControl>(), {});
        pages->setBackgroundStyle(PageControlBackgroundStyle::Minimal);
        pages->setHidesForSinglePage(true);
        pages->setPageIndicatorTintColor(ink::adaptive(0xfff9f1, 0x201b18, .45f, .45f));
        pages->setCurrentPageIndicatorTintColor(ink::primary());
        pages->addAction([this](const auto &) {
            const auto index = size_t(pages->currentPage());
            if (index >= spaces.size()) return;
            space = spaces[index];
            updateSpace();
        }, ControlEvent::ValueChanged);
        jump = place(spaceView, InkButton::create({.title = "이 공간으로 이동", .color = ink::point()}, [this] {
            if (hypr && space && hypr->focusWorkspace(space)) hide();
        }), {});
        windowList = place(spaceView, std::make_shared<ScrollView>(), {});
        quiet(*windowList);
    }

    // ---- Spaces ----

    void updateSpace() {
        spaces = hypr ? occupiedSpaces(hypr->windows()) : std::vector<int>{};
        space = chooseSpace(spaces, space);
        const bool shown = visible() && tab == Space && task();
        if (gate.update(shown, space)) {
            image->setImage(nullptr);
            previewStatus->setHidden(false);
        }
        if (tab != Space) return;
        if (!space) previewStatus->setText("사용 중인 작업 공간이 없습니다");
        else if (gate.space() && !image->image()) previewStatus->setText("화면을 불러오고 있습니다");
        if (!space) previewStatus->setHidden(false);
        spaceName->setText("작업 공간 " + std::to_string(space));
        pages->setNumberOfPages(int(spaces.size()));
        if (space) pages->setCurrentPage(int(std::ranges::find(spaces, space) - spaces.begin()));
        for (const ViewPtr &part : {ViewPtr(image), ViewPtr(spaceName), ViewPtr(jump), ViewPtr(windowList)}) part->setHidden(!space);

        std::vector<std::pair<std::string, std::string>> next;
        if (hypr && space)
            for (const auto *window : hypr->windowsOn(space))
                next.emplace_back(window->address, oneLine(window->title.empty() ? window->appClass : window->title));
        if (next != windows) {
            windows = std::move(next);
            const auto old = windowList->subviews();
            for (const auto &child : old)
                if (std::dynamic_pointer_cast<InkButton>(child) || std::dynamic_pointer_cast<InkText>(child) ||
                    std::dynamic_pointer_cast<InkIcon>(child)) child->removeFromSuperview();
            for (size_t i = 0; i < windows.size(); ++i) {
                const auto &[address, caption] = windows[i];
                const double y = kWindowRow * double(i);
                auto bring = InkButton::create({.title = "가져오기", .color = ink::point()}, [this, id = address] {
                    if (hypr && hypr->bringToCurrentSpace(id)) hide();
                });
                const double button = bring->fittingWidth();
                place(windowList, InkIcon::create("macwindow", 16, ink::primary()), {0, y + 10, 20, 20});
                place(windowList, InkText::create(font(15), ink::primary(), caption), {32, y, pageWidth - 32 - button - 12, kWindowRow});
                place(windowList, bring, {pageWidth - button, y, button, kWindowRow});
            }
            windowList->setContentSize({pageWidth, kWindowRow * double(windows.size())});
            windowList->setContentOffset({0, 0});
        }
        layoutSpace();
    }

    // The picture as large as its proportions let it be above the space's name and up to two of its windows.
    void layoutSpace() {
        const auto size = bodyFrame.size;
        spaceView->setFrame({0, 0, size.width, size.height});
        if (!space) {
            previewStatus->setFrame({0, 0, size.width, 24});
            return;
        }
        const double rows = kWindowRow * double(std::min<size_t>(windows.size(), 2));
        const double height = std::max(80., std::min(size.height - 48 - rows, size.width / aspect));
        const double width = std::round(height * aspect);
        image->setFrame({0, 0, width, height});
        previewStatus->setFrame({0, 0, size.width, 24});
        const double name = std::ceil(spaceName->textWidth());
        spaceName->setFrame({0, height + 8, name, kWindowRow});
        const auto dots = pages->sizeForNumberOfPages(int(spaces.size()));
        pages->setFrame({name + 12, height + 8 + (kWindowRow - dots.height) / 2, dots.width, dots.height});
        const double go = jump->fittingWidth();
        jump->setFrame({size.width - go, height + 8, go, kWindowRow});
        windowList->setFrame({0, height + 48, size.width, std::max(0., size.height - height - 48)});
    }

    // ---- Tasks ----

    void selectTab(Tab next) {
        if (tab == next) return;
        tab = next;
        tabs->setSelectedIndex(next, visible());
        if (visible()) update();
    }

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

    std::shared_ptr<uiui::Menu> menuFor(const std::string &id) {
        const auto *about = service ? service->task(id) : nullptr;
        if (!about) return nullptr;
        std::vector<std::shared_ptr<MenuElement>> rows;
        const auto add = [&](const char *title, const char *icon, agent::Action perform) {
            rows.push_back(uiui::Action::create(title, symbol(icon), {}, [life = lifetime(), perform](auto &) {
                if (!life.expired()) perform();
            }));
        };
        if (!answerText(*about).empty()) add("답변 복사", "doc.on.doc", [this, id] {
            choose(id);
            copyAnswer();
        });
        if (about->running()) add("작업 멈추기", "stop.fill", [this, id] {
            choose(id);
            cancelTask();
        });
        return uiui::Menu::create(std::move(rows));
    }

    void submit() override {
        const auto *selected = task();
        const auto with = selected ? selected->engine : std::string{};
        if (os_services::trim(field->displayText()).empty()) return;
        selectTab(Answer);
        ask(makeAsk(field->displayText(), with, selected && selected->lane == "deep", followUpSession(selected, with),
                    {false, false, false, false}));
    }

    bool key(const wayland::KeyInput &event) override {
        const bool control = event.modifiers & wayland::ModifierControl;
        switch (event.keysym) {
            case XKB_KEY_Up:
            case XKB_KEY_Down:
                if (!field->preedit().empty()) return false;
                choose(stepTask(tasks(), taskId, event.keysym == XKB_KEY_Down ? 1 : -1));
                return true;
            case XKB_KEY_Page_Up:
            case XKB_KEY_Page_Down: {
                const int direction = event.keysym == XKB_KEY_Page_Down ? 1 : -1;
                if (tab == Answer) transcript->page(direction);
                else if (tab == Tools) log->page(direction);
                return true;
            }
            case XKB_KEY_1:
            case XKB_KEY_2:
            case XKB_KEY_3:
                if (!control || !task()) return false;
                selectTab(Tab(event.keysym - XKB_KEY_1));
                return true;
            case XKB_KEY_n:
            case XKB_KEY_N:
                if (!control) return false;
                newQuestion();
                return true;
        }
        return false;
    }

    void refresh() override {
        resizeSheet(maxHeight);
        taskId = selectTask(tasks(), {}, taskId);
        rail->present(tasks(), taskId);
        const auto *current = task();
        const bool any = !tasks().empty();
        // One place to ask from: the list's, or without a list the page's.
        ask_->setHidden(!any);
        emptyTitle->setHidden(any);
        start->setHidden(any);
        title->setHidden(!current);
        for (const ViewPtr &part : {ViewPtr(question), head, body, editor}) part->setHidden(!current);
        if (!current) {
            updateSpace();
            return;
        }

        const bool running = current->running(), failed = current->status == "error";
        setHint("이어서 질문하세요");
        title->setText(current->title());
        const auto whole = oneLine(current->prompt);
        const bool more = whole != current->title() || title->textWidth() > pageBar->room();
        question->setText(whole);
        question->setHidden(!more);
        double y = kBar + 4;
        if (more) {
            const double height = std::min(72., std::ceil(question->sizeThatFits({pageWidth, 0}).height));
            question->setFrame({pageX, y, pageWidth, height});
            y += height + 12;
        }
        head->setFrame({pageX, y, pageWidth, kTabs});
        y += kTabs + 20;

        state->setHidden(running);
        state->setSymbol(failed ? "exclamationmark.circle" : current->status == "cancelled" ? "minus.circle" : "checkmark");
        state->setColor(failed ? ink::danger() : ink::primary());
        status->setText(running ? activity(*current)
                                : statusLabel(*current) + " · " + duration(current->finishedAtMs - current->createdAtMs));
        status->setTextColor(failed ? ink::danger() : ink::primary());
        const auto message = online() ? notice : std::string("에이전트에 연결하고 있습니다");
        engine->setText(message.empty() ? laneName(*current) : message);
        copy->setHidden(answerText(*current).empty());
        const double button = copy->isHidden() ? 0 : copy->fittingWidth() + 8;
        const double room = pageWidth - kTabsWidth - 16 - 32 - button;
        status->setFrame({32, 8, room, 22});
        engine->setFrame({32, 32, room, 20});
        copy->setFrame({pageWidth - kTabsWidth - 16 - button + 8, 11, std::max(0., button - 8), 40});

        bodyFrame = {pageX, y, pageWidth, editorY - y - 12};
        body->setFrame(bodyFrame);
        const ipr::Rect inside{0, 0, pageWidth, bodyFrame.size.height};
        transcript->view()->setHidden(tab != Answer);
        log->view()->setHidden(tab != Tools);
        spaceView->setHidden(tab != Space);
        if (tab == Answer) {
            std::string text = answerText(*current);
            if (!current->error.empty()) text += (text.empty() ? "" : "\n\n") + current->error;
            if (text.empty() && !running)
                text = current->status == "cancelled" ? "작업을 멈췄습니다." : "응답이 비어 있습니다.";
            transcript->present(taskId, text, inside);
        } else if (tab == Tools) {
            log->present(*current, inside);
        }
        updateSpace();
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
