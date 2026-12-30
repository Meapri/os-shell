#include "os_shell/agent/quick_agent_panel.hpp"

#include "panel_surface.hpp"
#include "transcript_view.hpp"

#include <xkbcommon/xkbcommon-keysyms.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace os_shell {
using namespace agent;
using namespace uiui;

namespace {
constexpr double kWidth = 584, kTallest = 520;
constexpr double kEdge = 24, kText = 56;
constexpr double kInset = InkButton::kInset;
constexpr double kEditorTop = 12, kEditor = 56;
constexpr double kTools = 72, kRow = 40;
constexpr double kBottom = 12;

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

enum class Menu { None, Sources, Engines };
} // namespace

struct QuickAgentPanel::Impl final : PanelSurface {
    explicit Impl(ShellContext &context) : PanelSurface(context, {}) {}
    Snapshot snapshot() const;

    ContextFlags context;
    std::string engine;
    bool deep = false, restore = false, engineChosen = false;
    Menu menu = Menu::None;
    std::vector<std::string> engineIds;
    // What went along with the question on screen. Turning a source on sends nothing by itself.
    std::string sent, sentWith;
    double listHeight = 0;

    ButtonPtr add, engineButton, deepButton, copy, openHub, blank;
    std::array<ButtonPtr, sources.size()> sourceRows, removers;
    std::array<TextPtr, sources.size()> names, details;
    std::vector<ButtonPtr> engineRows;
    ViewPtr sourceMenu, engineMenu, list, conversation, noticeRow;
    TextPtr question, share, status, info;
    IconPtr state, noticeIcon;
    std::shared_ptr<TranscriptView> transcript;

    void open(const std::string &initial) {
        const auto output = outputSize();
        const int top = int(std::lround(output.height * .2));
        const int tallest = std::max(240, std::min(int(kTallest), output.height - top - 24 - 48));
        auto config = wayland::panels::quickAgent({int(kWidth), tallest});
        config.margins.top = top;
        if (!prepare(config)) return;
        if (!visible() || !initial.empty()) {
            if (!restore || !initial.empty()) taskId.clear();
            menu = Menu::None;
            if (!initial.empty() || !restore) setDraft(initial);
        }
        show();
    }

    void closing() override { restore = asking || (task() && task()->running()); }

    void build() override {
        placeEditor(sheet, {kEdge, kEditorTop, kWidth - 2 * kEdge, kEditor});
        add = place(sheet, InkButton::create({}, [this] { toggleMenu(Menu::Sources); }), {});
        engineButton = place(sheet, InkButton::create({}, [this] { toggleMenu(Menu::Engines); }), {});
        deepButton = place(sheet, InkButton::create({}, [this] {
            deep = !deep;
            refresh();
        }), {});

        sourceMenu = place(sheet, std::make_shared<View>(), {0, kTools + kRow, kWidth, kRow * sources.size()});
        list = place(sheet, std::make_shared<View>(), {0, kTools + kRow, kWidth, kRow});
        for (size_t i = 0; i < sources.size(); ++i) {
            sourceRows[i] = place(sourceMenu, InkButton::create({}, [this, i] { toggle(i); }),
                                  {kEdge - kInset, kRow * double(i), kWidth - 2 * (kEdge - kInset), kRow});
            details[i] = place(sourceMenu, InkText::create(font(14), ink::sub()), {200, kRow * double(i), 312, kRow});
            details[i]->setTextAlignment(TextAlignment::Right);
            names[i] = place(list, InkText::create(font(14), ink::primary(), sources[i].title), {});
            removers[i] = place(list, InkButton::create({.icon = "xmark", .color = ink::sub(), .iconSize = 12},
                                                        [this, i] { toggle(i); }), {});
        }
        engineMenu = place(sheet, std::make_shared<View>(), {0, kTools + kRow, kWidth, kRow});

        noticeRow = place(sheet, std::make_shared<View>(), {0, 0, kWidth, kRow});
        noticeIcon = place(noticeRow, InkIcon::create({}, 16, ink::wait()), {kEdge, 10, 20, 20});
        info = place(noticeRow, InkText::create(font(14), ink::primary()), {kText, 0, kWidth - kText - kEdge, kRow});

        conversation = place(sheet, std::make_shared<View>(), {0, 0, kWidth, 100});
        question = place(conversation, InkText::create(font(16, FontWeight::Semibold), ink::primary()), {});
        share = place(conversation, InkText::create(font(13), ink::sub()), {});
        share->setTextAlignment(TextAlignment::Right);
        state = place(conversation, InkIcon::create({}, 16, ink::primary()), {kEdge, 34, 20, 20});
        place(conversation, spinner, {kEdge, 34, 20, 20});
        status = place(conversation, InkText::create(font(14), ink::sub()), {});
        const auto action = [this](const char *title, Action perform) {
            return place(conversation, InkButton::create({.title = title, .color = ink::point()}, std::move(perform)), {});
        };
        copy = action("복사", [this] { copyAnswer(); });
        blank = action("새 질문", [this] { newQuestion(); });
        openHub = action("작업에서 열기", [this] { goToHub(); });
        transcript = TranscriptView::create();
        conversation->addSubview(transcript->view());
    }

    void toggleMenu(Menu wanted) {
        menu = menu == wanted ? Menu::None : wanted;
        refresh();
    }

    void toggle(size_t i) {
        auto &flag = context.*sources[i].value;
        flag = !flag;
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
            for (const auto &row : engineRows) row->removeFromSuperview();
            engineRows.clear();
            for (size_t i = 0; i < engineIds.size(); ++i) {
                engineRows.push_back(place(engineMenu, InkButton::create({}, [this, id = engineIds[i]] {
                    engine = id;
                    engineChosen = true;
                    menu = Menu::None;
                    refresh();
                }), {kEdge - kInset, kRow * double(i), kWidth - 2 * (kEdge - kInset), kRow}));
            }
            engineMenu->setFrame({0, kTools + kRow, kWidth, kRow * double(engineIds.size())});
        }
    }

    // The line of tools under the editor, and the menu it opened.
    void layoutTools() {
        const auto trailing = [&](Menu which) { return menu == which ? "chevron.up" : "chevron.down"; };
        add->setLook({.title = "추가", .icon = "plus", .trailing = trailing(Menu::Sources), .size = 15, .titleX = 32});
        add->setFrame({kEdge - kInset, kTools, add->fittingWidth(), kRow});
        deepButton->setLook({.title = "깊이 생각하기", .icon = deep ? "checkmark.circle.fill" : "circle",
                             .color = deep ? ink::point() : ink::primary(), .size = 15, .strong = deep});
        // The room of the bolder title, so that the engine beside it stays where it is.
        const double deepWidth = deepButton->fittingWidth() + (deep ? 0 : 3);
        deepButton->setFrame({kWidth - kEdge + kInset - deepWidth, kTools, deepWidth, kRow});
        engineButton->setHidden(engineIds.empty());
        engineButton->setLook({.title = engineName(engine), .trailing = trailing(Menu::Engines), .size = 15});
        const double engineWidth = engineButton->fittingWidth();
        engineButton->setFrame({kWidth - kEdge + kInset - deepWidth - 8 - engineWidth, kTools, engineWidth, kRow});

        const auto *hypr = ctx.services.hypr;
        const auto *window = hypr ? hypr->activeWindow() : nullptr;
        double x = kText, line = 0;
        for (size_t i = 0; i < sources.size(); ++i) {
            const bool on = context.*sources[i].value;
            sourceRows[i]->setLook({.title = sources[i].title, .icon = sources[i].icon, .trailing = on ? "checkmark" : "",
                                    .size = 15, .strong = on, .spread = true, .titleX = 32});
            details[i]->setText(i == 0 ? window ? oneLine(window->title) : "열린 창이 없습니다" : "");
            details[i]->setFrame({200, kRow * double(i), kWidth - kEdge - 200 - (on ? 32 : 0), kRow});
            names[i]->setHidden(!on);
            removers[i]->setHidden(!on);
            if (!on) continue;
            const double name = std::ceil(names[i]->textWidth());
            if (x + name + kRow > kWidth - kEdge) {
                x = kText;
                line += kRow;
            }
            names[i]->setFrame({x, line, name, kRow});
            removers[i]->setFrame({x + name - 2, line, kRow, kRow});
            x += name + kRow + 8;
        }
        for (size_t i = 0; i < engineRows.size(); ++i) {
            const bool on = engineIds[i] == engine;
            engineRows[i]->setLook({.title = engineName(engineIds[i]), .trailing = on ? "checkmark" : "", .size = 15,
                                    .strong = on, .spread = true});
        }
        listHeight = context == ContextFlags{false, false, false, false} ? 0 : line + kRow;
        list->setFrame({0, kTools + kRow, kWidth, listHeight});
    }

    std::string shared() const {
        std::string names;
        for (const auto &source : sources)
            if (context.*source.value) names += (names.empty() ? "" : ", ") + std::string(source.title);
        return names;
    }

    void newQuestion() {
        taskId.clear();
        restore = false;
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
        menu = Menu::None;
        sentWith = shared();
        sent = text;
        ask(makeAsk(text, engine, deep, followUpSession(task(), engine), context));
        refresh();
    }

    bool key(const wayland::KeyInput &event) override {
        if (event.keysym == XKB_KEY_Escape && menu != Menu::None && field->preedit().empty()) {
            toggleMenu(menu);
            return true;
        }
        if (menu == Menu::None && task() && (event.keysym == XKB_KEY_Page_Up || event.keysym == XKB_KEY_Page_Down)) {
            transcript->page(event.keysym == XKB_KEY_Page_Down ? 1 : -1);
            return true;
        }
        return false;
    }

    // One sentence, and only while something is wrong or was just done.
    double layoutNotice(double y) {
        std::string message = notice;
        std::string icon = "info.circle";
        if (message.empty() && !online()) {
            message = "에이전트에 연결하고 있습니다. 질문은 여기에 그대로 둡니다.";
            icon = "wifi.slash";
        } else if (message.empty() && service && !service->status().configError.empty()) {
            message = service->status().configError;
            icon = "exclamationmark.triangle";
        }
        noticeRow->setHidden(message.empty());
        if (message.empty()) return y;
        info->setText(message);
        noticeIcon->setSymbol(icon);
        noticeRow->setFrame({0, y, kWidth, kRow});
        return y + kRow;
    }

    double layoutConversation(const os_services::AgentTask &current, double y) {
        const bool running = current.running();
        const bool failed = current.status == "error";
        const auto &answer = answerText(current);
        question->setText(oneLine(current.prompt));
        const bool ours = !sentWith.empty() && oneLine(sent) == question->text();
        share->setText(ours ? sentWith + " 보냄" : "");
        const double shareWidth = ours ? std::ceil(share->textWidth()) + 1 : 0;
        share->setFrame({kWidth - kEdge - shareWidth, 0, shareWidth, 26});
        question->setFrame({kEdge, 0, kWidth - 2 * kEdge - (ours ? shareWidth + 24 : 0), 24});

        double x = kWidth - kEdge + kInset;
        const auto trail = [&](const ButtonPtr &button, bool shown) {
            button->setHidden(!shown);
            if (!shown) return;
            const double w = button->fittingWidth();
            x -= w;
            button->setFrame({x, 24, w, kRow});
        };
        trail(openHub, true);
        trail(blank, !running);
        trail(copy, !running && !answer.empty());
        state->setHidden(running);
        state->setSymbol(failed ? "exclamationmark.circle" : current.status == "cancelled" ? "minus.circle" : "checkmark");
        state->setColor(failed ? ink::danger() : ink::primary());
        status->setText(running ? progress(current, wallClockMs())
                                : statusLabel(current) + " · " + duration(current.finishedAtMs - current.createdAtMs));
        status->setTextColor(failed ? ink::danger() : ink::sub());
        status->setFrame({kText, 24, x - kText - 8, kRow});

        std::string text = answer;
        if (!current.error.empty()) text += (text.empty() ? "" : "\n\n") + current.error;
        if (text.empty() && !running) text = current.status == "cancelled" ? "작업을 멈췄습니다." : "응답이 비어 있습니다.";
        transcript->view()->setHidden(text.empty());
        if (text.empty()) {
            conversation->setFrame({0, y, kWidth, 64});
            return y + 64;
        }
        constexpr double top = 24 + kRow + 14; // 24 from the letters above
        const double room = maxHeight - y - top - kEdge;
        const auto present = [&](double height) {
            transcript->present(taskId, text, {kEdge, top, kWidth - kEdge - 8, height});
            return std::clamp(std::ceil(transcript->height()), 24., std::max(24., room));
        };
        double height = std::clamp(std::ceil(transcript->height()), 24., std::max(24., room));
        if (const double wanted = present(height); wanted != height) height = present(wanted);
        conversation->setFrame({0, y, kWidth, top + height});
        return y + top + height + kEdge - kBottom;
    }

    void refresh() override {
        syncEngines();
        layoutTools();
        const auto *current = task();
        const bool talks = current && menu == Menu::None;
        const bool changed = conversation->isHidden() == talks || sourceMenu->isHidden() == (menu == Menu::Sources) ||
                             engineMenu->isHidden() == (menu == Menu::Engines);
        sourceMenu->setHidden(menu != Menu::Sources);
        engineMenu->setHidden(menu != Menu::Engines);
        list->setHidden(menu != Menu::None);
        conversation->setHidden(!talks);
        setHint(current ? "이어서 질문하세요" : "무엇을 도와드릴까요?");
        double y = kTools + kRow;
        y += menu == Menu::Sources ? kRow * double(sources.size())
             : menu == Menu::Engines ? kRow * double(engineIds.size()) : listHeight;
        y = layoutNotice(y);
        if (talks) y = layoutConversation(*current, y + 8);
        setBusy(spinner, talks && current->running() && visible());
        resizeSheet(y + kBottom, changed);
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
