#include "os_shell/agent/agent_hub_panel.hpp"

#include "agent_logic.hpp"
#include "panel_surface.hpp"
#include "rgba_image.hpp"
#include "transcript_view.hpp"
#include "widgets.hpp"

#include "UiUi/Views/ScrollView/ScrollView.h"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace os_shell {

using namespace uiui;
using namespace agent;
using os_services::AgentTask;
using os_services::HyprWindow;

namespace {
constexpr double kWidth = 920;
constexpr double kHeight = 600;
constexpr double kBar = 56;
constexpr double kSidebar = 310;
constexpr double kInset = 18;
constexpr double kDetailX = kSidebar + kInset;
constexpr double kDetailWidth = kWidth - kSidebar - 2 * kInset;
constexpr double kPreviewTop = kBar + 14;
constexpr double kPreviewHeight = 196;
constexpr double kPictureWidth = 288;
constexpr double kPictureHeight = 180;
constexpr double kFieldHeight = 44;
constexpr double kFieldTop = kHeight - 16 - kFieldHeight;
constexpr double kRowHeight = 64;
constexpr size_t kWindowChips = 3;

void setText(Label &label, const std::string &text) {
    if (label.text() != text) {
        label.setText(text);
    }
}

void setHidden(View &view, bool hidden) {
    if (view.isHidden() != hidden) {
        view.setHidden(hidden);
    }
}

std::string windowTitle(const HyprWindow &window) {
    return !window.title.empty() ? oneLine(window.title) : !window.appClass.empty() ? window.appClass : "창";
}

// One task in the list.
class TaskRow final : public HoverControl {
    public:
    static std::shared_ptr<TaskRow> create(std::function<void()> cancel) {
        auto row = std::make_shared<TaskRow>();
        row->title_ = makeLabel(font(13.5, FontWeight::Semibold), ink::primary());
        row->detail_ = makeLabel(font(12), ink::muted());
        row->badge_ = Chip::create(Chip::Style::Badge, "");
        row->badge_->setFontSize(11.5);
        row->dot_ = StatusDot::create();
        row->cancel_ = Chip::create(Chip::Style::Destructive, "", "xmark");
        row->cancel_->setFontSize(10.5);
        row->cancel_->onTap(std::move(cancel));
        for (const auto &view : std::initializer_list<std::shared_ptr<View>>{
                 row->title_, row->detail_, row->badge_, row->dot_, row->cancel_
             }) {
            row->addSubview(view);
        }
        round(*row, 14);
        row->trackHover();
        row->appearanceDidChange();
        return row;
    }

    void show(const AgentTask &task, int64_t now) {
        setText(*title_, task.title().empty() ? "제목 없는 작업" : task.title());
        std::string detail = engineLane(task);
        if (const auto when = relativeTime(task.createdAtMs, now); !when.empty()) {
            detail += " · " + when;
        }
        if (!task.toolLog.empty()) {
            detail += " · 도구 " + std::to_string(task.toolLog.size());
        }
        setText(*detail_, detail);
        badge_->setTitle(statusLabel(task));
        dot_->setColor(statusColor(task.status));
        cancel_->setHidden(!task.running());
        setNeedsLayout();
    }

    protected:
    void layoutSubviews() override {
        HoverControl::layoutSubviews();
        const double width = bounds().size.width;
        const double badge = badge_->fittingWidth();
        place(*dot_, {12, 11 + (20 - StatusDot::kSize) / 2, StatusDot::kSize, StatusDot::kSize});
        place(*badge_, {width - 10 - badge, 10, badge, 22});
        place(*title_, {28, 11, width - 10 - badge - 8 - 28, 20});
        const double end = cancel_->isHidden() ? width - 12 : width - 40;
        place(*detail_, {28, 34, end - 28, 18});
        place(*cancel_, {width - 10 - 22, 36, 22, 22});
    }

    void appearanceDidChange() override {
        static const Color clear = Color::clear();
        setBackgroundColor(isSelected() ? ink::hover() : isHovered() || isHighlighted() ? ink::subtle() : clear);
    }

    private:
    std::shared_ptr<Label> title_, detail_;
    std::shared_ptr<Chip> badge_, cancel_;
    std::shared_ptr<StatusDot> dot_;
};
} // namespace

struct AgentHubPanel::Impl {
    ShellContext &context;
    PanelSurface surface;
    PreviewGate preview;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    int changedHandler = 0, deltaHandler = 0, windowsHandler = 0, frameHandler = 0, failedHandler = 0;

    // ---- State ----

    std::string taskId;
    int wantedSpace = 0;
    std::string windowAddress;
    uint64_t previewFrames = 0;
    std::string previewError;
    // nullopt until the user decides: open unless the preview needs the room.
    std::optional<bool> logOpen;
    std::string fullRequested;
    bool pending = false;
    unsigned requests = 0;
    std::string notice;
    // Runs once the surface is gone: Hyprland then gives the focus back to the window that had it.
    std::function<void()> afterHidden;
    std::unique_ptr<wayland::Timer> afterHiddenTimer;

    // ---- Views ----

    std::shared_ptr<Label> title;
    std::shared_ptr<Chip> runningChip, newTaskButton, closeButton;
    std::vector<std::pair<int, std::shared_ptr<Chip>>> spaceChips;
    double spaceX = 0;

    std::shared_ptr<ScrollView> list;
    std::vector<std::pair<std::string, std::shared_ptr<TaskRow>>> rows;
    std::shared_ptr<Label> emptyListLabel;

    std::shared_ptr<View> previewCard, pictureWell;
    std::shared_ptr<ImageView> picture;
    std::shared_ptr<Label> pictureLabel, spaceTitle, moreWindows;
    std::shared_ptr<Chip> liveBadge, bringButton, goButton;
    std::array<std::shared_ptr<Chip>, kWindowChips> windowChips;
    std::vector<std::string> windowAddresses;

    std::shared_ptr<View> detail;
    std::shared_ptr<Label> promptLabel, metaLabel;
    std::shared_ptr<StatusDot> statusDot;
    std::shared_ptr<Chip> stopButton, copyButton;
    std::shared_ptr<View> logCard;
    std::shared_ptr<Chip> logToggle;
    std::shared_ptr<TranscriptView> logView, transcript;
    std::shared_ptr<LinuxTextField> field;
    const char *placeholder = nullptr;
    std::shared_ptr<Chip> sendButton;
    std::shared_ptr<View> emptyView;

    explicit Impl(ShellContext &shell)
        : context(shell), surface(shell, wayland::panels::agentHub({int(kWidth), int(kHeight)})),
          preview(shell.services.screencopy) {
        surface.build = [this] { build(); };
        surface.onEscape = [this] { hide(); };
        surface.onKey = [this](const wayland::KeyInput &key) { return handleKey(key); };
        surface.onHidden = [this] { didHide(); };
        if (auto *service = agent()) {
            changedHandler = service->changed.connect([this] { refresh(); });
            deltaHandler = service->delta.connect([this](const std::string &id, const std::string &) {
                if (id == taskId && surface.isOpen()) {
                    showAnswer();
                }
            });
        }
        if (auto *service = context.services.hypr) {
            windowsHandler = service->changed.connect([this] { refresh(); });
        }
        if (auto *service = context.services.screencopy) {
            frameHandler = service->previewFrame.connect([this](os_services::ImagePtr frame) { showFrame(frame); });
            failedHandler = service->previewFailed.connect([this](const std::string &error) {
                if (preview.space()) {
                    previewError = error;
                    preview.failed();
                    showPicture(nullptr);
                }
            });
        }
    }

    ~Impl() {
        disconnect();
    }

    void disconnect() {
        *alive = false;
        preview.close();
        if (auto *service = agent()) {
            service->changed.disconnect(std::exchange(changedHandler, 0));
            service->delta.disconnect(std::exchange(deltaHandler, 0));
        }
        if (auto *service = context.services.hypr) {
            service->changed.disconnect(std::exchange(windowsHandler, 0));
        }
        if (auto *service = context.services.screencopy) {
            service->previewFrame.disconnect(std::exchange(frameHandler, 0));
            service->previewFailed.disconnect(std::exchange(failedHandler, 0));
        }
        afterHidden = {};
        if (afterHiddenTimer) {
            afterHiddenTimer->stop();
        }
        surface.close(false);
    }

    os_services::AgentService *agent() const {
        return context.services.agent;
    }

    const AgentTask *task() const {
        return agent() && !taskId.empty() ? agent()->task(taskId) : nullptr;
    }

    std::vector<int> spaces() const {
        return context.services.hypr ? occupiedSpaces(context.services.hypr->windows()) : std::vector<int>{};
    }

    // ---- Opening and closing ----

    void open(const std::string &focus) {
        if (!*alive) {
            return;
        }
        afterHidden = {};
        if (afterHiddenTimer) {
            afterHiddenTimer->stop();
        }
        const bool opens = !surface.isOpen();
        if (agent()) {
            taskId = selectTask(agent()->tasks(), focus, taskId);
        }
        if (opens) {
            notice.clear();
            previewError.clear();
            if (context.services.hypr) {
                context.services.hypr->update();
            }
            surface.open();
            field->becomeFirstResponder();
            surface.host()->textInputStateDidChange();
        }
        refresh();
        revealSelection();
    }

    void clearPicture() {
        if (picture) {
            picture->setImage(nullptr);
        }
        if (liveBadge) {
            setHidden(*liveBadge, true);
        }
        if (livePlate) {
            setHidden(*livePlate, true);
        }
    }

    void hide() {
        // Before the fade, not after it: drop capture and the last PIP bitmap immediately.
        preview.close();
        clearPicture();
        surface.close();
    }

    void didHide() {
        preview.close();
        clearPicture();
        if (transcript) {
            transcript->clear();
            logView->clear();
            field->setText({});
        }
        if (afterHidden) {
            if (!afterHiddenTimer) {
                afterHiddenTimer = std::make_unique<wayland::Timer>(context.app.loop(), [this] {
                    if (const auto action = std::exchange(afterHidden, {})) {
                        action();
                    }
                });
            }
            afterHiddenTimer->start(std::chrono::milliseconds(25));
        }
    }

    void hideThen(std::function<void()> action) {
        afterHidden = std::move(action);
        hide();
    }

    // ---- Tasks ----

    void select(const std::string &id) {
        if (id == taskId) {
            return;
        }
        taskId = id;
        notice.clear();
        ++requests;
        pending = false;
        refresh();
        revealSelection();
    }

    void revealSelection() {
        for (const auto &[id, row] : rows) {
            if (id == taskId) {
                list->layoutIfNeeded();
                auto frame = row->layer()->bounds();
                frame.origin.y = row->center().y - frame.size.height / 2 - 6;
                frame.size.height += 12;
                frame.origin.x = 0;
                list->scrollRectToVisible(frame);
            }
        }
    }

    void sendFollowUp(bool asDeep) {
        const auto text = field->displayText();
        const auto *shown = task();
        if (!agent() || text.find_first_not_of(" \t\n") == text.npos) {
            return;
        }
        if (pending || (shown && shown->running())) {
            return;
        }
        std::string engine = shown && !shown->engine.empty() ? shown->engine : agent()->status().defaultEngine;
        const ContextFlags nothing{false, false, false, false};
        const auto ask = makeAsk(
            text, engine, asDeep || (shown && shown->lane == "deep"), followUpSession(shown, engine), nothing
        );
        const unsigned request = ++requests;
        pending = true;
        notice.clear();
        setDraft({});
        agent()->ask(ask, [this, request, text, alive = std::weak_ptr(alive)](bool ok, const std::string &reply) {
            const auto living = alive.lock();
            // Somebody who has gone on to another task stays there.
            if (!living || !*living || request != requests) {
                return;
            }
            pending = false;
            if (ok) {
                taskId = reply;
            } else {
                notice = reply;
                if (surface.isOpen() && field->displayText().empty()) {
                    setDraft(text);
                }
            }
            refresh();
            if (ok && surface.isOpen()) {
                revealSelection();
            }
        });
        refresh();
    }

    void setDraft(const std::string &text) {
        surface.resetComposition(*field);
        field->setText(text);
        surface.host()->textInputStateDidChange();
    }

    void newTask() {
        hide();
        if (context.actions.openQuickAgent) {
            context.actions.openQuickAgent("");
        }
    }

    bool handleKey(const wayland::KeyInput &key) {
        const bool control = key.modifiers & wayland::ModifierControl;
        const bool other = key.modifiers & (wayland::ModifierAlt | wayland::ModifierLogo);
        if (other) {
            return false;
        }
        switch (key.keysym) {
            case XKB_KEY_Return:
            case XKB_KEY_KP_Enter:
                if (!key.repeats) {
                    sendFollowUp(key.modifiers & wayland::ModifierShift);
                }
                return true;
            case XKB_KEY_Up:
            case XKB_KEY_KP_Up:
            case XKB_KEY_Down:
            case XKB_KEY_KP_Down:
                if (agent()) {
                    const bool up = key.keysym == XKB_KEY_Up || key.keysym == XKB_KEY_KP_Up;
                    select(stepTask(agent()->tasks(), taskId, up ? -1 : 1));
                }
                return true;
            case XKB_KEY_v:
            case XKB_KEY_V:
                if (control) {
                    surface.pasteInto(field);
                }
                return control;
            case XKB_KEY_c:
            case XKB_KEY_C:
                if (control) {
                    const std::pair<size_t, size_t> ends = std::minmax({field->anchor(), field->caret()});
                    const auto [from, to] = ends;
                    surface.copy(from != to ? field->text().substr(from, to - from) : transcript->text());
                }
                return control;
            default:
                return false;
        }
    }

    // ---- Agent Spaces ----

    void tapSpace(int space) {
        if (space == preview.space()) {
            focusSpace();
            return;
        }
        wantedSpace = space;
        windowAddress.clear();
        refresh();
    }

    void focusSpace() {
        if (const int space = preview.space()) {
            hideThen([this, space] { context.services.hypr->focusWorkspace(space); });
        }
    }

    void bringWindow() {
        if (!windowAddress.empty()) {
            hideThen([this, address = windowAddress] { context.services.hypr->bringToCurrentSpace(address); });
        }
    }

    void showFrame(const os_services::ImagePtr &frame) {
        if (!preview.space() || !surface.isOpen()) {
            return;
        }
        previewError.clear();
        ++previewFrames;
        showPicture(frame);
    }

    void showPicture(const os_services::ImagePtr &frame) {
        if (!picture) {
            return;
        }
        picture->setImage(imageFromRgba(frame));
        setHidden(*pictureLabel, frame != nullptr);
        setText(*pictureLabel, previewError.empty() ? "미리보기를 불러오는 중" : "미리보기를 볼 수 없어요");
        setHidden(*liveBadge, !frame);
        setHidden(*livePlate, !frame);
        if (frame) {
            // In the picture's own proportions, centered.
            const double factor =
                std::min(kPictureWidth / frame->width, kPictureHeight / frame->height);
            const double width = frame->width * factor;
            const double height = frame->height * factor;
            const double x = (kPictureWidth - width) / 2;
            const double y = (kPictureHeight - height) / 2;
            place(*picture, {x, y, width, height});
            for (const auto &view : std::initializer_list<std::shared_ptr<View>>{livePlate, liveBadge}) {
                place(*view, {x + 7, y + 7, liveBadge->fittingWidth(), 20});
            }
        }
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
        // Top bar
        title = add(makeLabel(font(17, FontWeight::Bold), ink::primary(), "에이전트 허브"), content);
        const double titleWidth = textWidth(*title);
        place(*title, {kInset + 2, 12, titleWidth, 32});
        runningChip = add(Chip::create(Chip::Style::Badge, ""), content);
        runningChip->setFontSize(12);
        closeButton = button(Chip::Style::Subtle, "", "xmark", content, [this] { hide(); });
        place(*closeButton, {kWidth - 14 - 32, 12, 32, 32});
        newTaskButton = button(Chip::Style::Accent, "새 작업", "plus", content, [this] { newTask(); });
        const double newWidth = newTaskButton->fittingWidth();
        place(*newTaskButton, {kWidth - 14 - 32 - 8 - newWidth, 12, newWidth, 32});
        place(*add(makeFill(ink::hairline()), content), {0, kBar, kWidth, 1});
        place(*add(makeFill(ink::hairline()), content), {kSidebar, kBar, 1, kHeight - kBar});

        // Tasks
        list = add(std::make_shared<ScrollView>(), content);
        list->setClipsToBounds(true);
        list->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
        place(*list, {0, kBar + 1, kSidebar, kHeight - kBar - 1});
        emptyListLabel = add(makeLabel(font(13), ink::muted(), "아직 작업이 없어요"), content);
        emptyListLabel->setTextAlignment(TextAlignment::Center);
        place(*emptyListLabel, {0, kBar + 24, kSidebar, 20});

        buildDetail();
        // Over the detail, which spans the whole pane and would take its clicks.
        buildPreview();

        emptyView = add(std::make_shared<View>(), content);
        emptyView->setUserInteractionEnabled(false);
        auto glyph = add(std::make_shared<ImageView>(symbol("sparkles", 28)), emptyView);
        glyph->setTintColor(ink::muted());
        const auto size = glyph->sizeThatFits({});
        auto text = add(
            makeLabel(font(14, FontWeight::Medium), ink::secondary(), "진행 중인 에이전트 작업이 없어요 · Win+K로 바로 시작해 보세요"),
            emptyView
        );
        text->setTextAlignment(TextAlignment::Center);
        place(*emptyView, {kDetailX, 0, kDetailWidth, 80});
        place(*glyph, {(kDetailWidth - size.width) / 2, 0, size.width, size.height});
        place(*text, {0, size.height + 12, kDetailWidth, 22});
    }

    void buildPreview() {
        previewCard = add(makeFill(ink::subtle(), 18), surface.content());
        previewCard->setUserInteractionEnabled(true);
        place(*previewCard, {kDetailX, kPreviewTop, kDetailWidth, kPreviewHeight});
        pictureWell = add(makeFill(ink::subtle(), 11), previewCard);
        pictureWell->setClipsToBounds(true);
        place(*pictureWell, {8, 8, kPictureWidth, kPictureHeight});
        picture = add(std::make_shared<ImageView>(), pictureWell);
        picture->setContentGravity(ipr::ContentGravity::Resize);
        pictureLabel = add(makeLabel(font(12.5, FontWeight::Medium), ink::muted()), pictureWell);
        pictureLabel->setTextAlignment(TextAlignment::Center);
        place(*pictureLabel, {0, (kPictureHeight - 20) / 2, kPictureWidth, 20});
        // On top of any picture: its own dark plate with white text.
        liveBadge = add(Chip::create(Chip::Style::Badge, "LIVE", "circle.fill"), pictureWell);
        liveBadge->setOverrideUserInterfaceStyle(UserInterfaceStyle::Dark);
        liveBadge->setFontSize(10);
        liveBadge->setSymbolColor(ink::red());
        auto plate = makeFill(Color(0, 0, 0, 0.62f), 10);
        pictureWell->insertSubview(plate, 1);
        livePlate = plate;

        const double x = 8 + kPictureWidth + 14;
        const double width = kDetailWidth - x - 12;
        spaceTitle = add(makeLabel(font(15, FontWeight::Bold), ink::primary()), previewCard);
        place(*spaceTitle, {x, 10, width - 40, 22});
        moreWindows = add(makeLabel(font(12, FontWeight::Medium), ink::muted()), previewCard);
        moreWindows->setTextAlignment(TextAlignment::Right);
        place(*moreWindows, {x + width - 80, 10, 80, 22});
        for (size_t index = 0; index < kWindowChips; ++index) {
            windowChips[index] = button(Chip::Style::Toggle, "", "macwindow", previewCard, [this, index] {
                if (index < windowAddresses.size()) {
                    windowAddress = windowAddresses[index];
                    refresh();
                }
            });
            windowChips[index]->setFontSize(12);
            windowChips[index]->setLeadingAligned(true);
            place(*windowChips[index], {x, 38 + 29 * double(index), width, 25});
        }
        bringButton = button(Chip::Style::Accent, "이 창 현재 공간으로 가져오기", "arrow.down.circle", previewCard, [this] {
            bringWindow();
        });
        bringButton->setFontSize(12.5);
        place(*bringButton, {x, kPreviewHeight - 10 - 28 - 5 - 28, width, 28});
        goButton = button(Chip::Style::Subtle, "공간으로 이동", "arrow.up.right", previewCard, [this] { focusSpace(); });
        goButton->setFontSize(12.5);
        place(*goButton, {x, kPreviewHeight - 10 - 28, width, 28});
    }

    void buildDetail() {
        detail = add(std::make_shared<View>(), surface.content());
        place(*detail, {kDetailX, kBar, kDetailWidth, kHeight - kBar});
        promptLabel = add(makeLabel(font(15.5, FontWeight::Bold), ink::primary()), detail);
        statusDot = add(StatusDot::create(), detail);
        metaLabel = add(makeLabel(font(12.5, FontWeight::Medium), ink::muted()), detail);
        stopButton = button(Chip::Style::Destructive, "중지", "stop.fill", detail, [this] {
            if (task()) {
                agent()->cancel(taskId);
            }
        });
        copyButton = button(Chip::Style::Subtle, "복사", "doc.on.doc", detail, [this] {
            surface.copy(transcript->text());
        });
        logCard = add(makeFill(ink::subtle(), 12), detail);
        logCard->setUserInteractionEnabled(true);
        logCard->setClipsToBounds(true);
        logToggle = button(Chip::Style::Ghost, "", "chevron.right", logCard, [this] {
            logOpen = !isLogOpen();
            refresh();
        });
        logToggle->setFontSize(12.5);
        logToggle->setLeadingAligned(true);
        logView = add(TranscriptView::create(TranscriptView::Style::Log), logCard);
        transcript = add(TranscriptView::create(TranscriptView::Style::Answer), detail);

        auto well = add(makeFill(ink::subtle(), kFieldHeight / 2), detail);
        well->setUserInteractionEnabled(true);
        place(*well, {0, kFieldTop - kBar, kDetailWidth, kFieldHeight});
        field = add(makePromptField(), well);
        field->setFont(font(15));
        field->setTextColor(ink::primary());
        field->setTintColor(ink::accent());
        field->setContentInsets({0, 16, 0, 8});
        field->setFrame({0, 0, kDetailWidth - kFieldHeight, kFieldHeight});
        field->setOnChange([this](LinuxTextField &) { refreshSendButton(); });
        sendButton = button(Chip::Style::Accent, "", "arrow.up", well, [this] { sendFollowUp(false); });
        sendButton->setFontSize(15);
        place(*sendButton, {kDetailWidth - 38, 6, 32, 32});
    }

    // ---- Following the services ----

    void refresh() {
        if (!surface.isBuilt() || !surface.isOpen()) {
            return;
        }
        const auto occupied = spaces();
        const int space = chooseSpace(occupied, wantedSpace);
        if (preview.update(true, space)) {
            previewError.clear();
            showPicture(nullptr);
        }
        if (agent()) {
            taskId = selectTask(agent()->tasks(), taskId, taskId);
        }
        refreshBar(occupied, space);
        refreshList();
        refreshPreview(space);
        refreshDetail(space != 0);
    }

    void refreshBar(const std::vector<int> &occupied, int space) {
        const int running = agent() ? agent()->runningCount() : 0;
        double x = kInset + 2 + title->bounds().size.width + 10;
        setHidden(*runningChip, running == 0);
        if (running) {
            runningChip->setTitle(std::to_string(running) + "개 실행 중");
            const double width = runningChip->fittingWidth();
            place(*runningChip, {x, 16, width, 24});
            x += width;
        }
        x = std::max(x + 14, kDetailX);
        std::vector<int> shown;
        for (const auto &[id, chip] : spaceChips) {
            shown.push_back(id);
        }
        if (shown != occupied) {
            for (const auto &[id, chip] : spaceChips) {
                chip->removeFromSuperview();
            }
            spaceChips.clear();
            for (const int id : occupied) {
                auto chip = button(
                    Chip::Style::Toggle, "", nullptr, surface.content(), [this, id] { tapSpace(id); }
                );
                chip->setFontSize(12.5);
                chip->setTitle("Space " + std::to_string(id));
                spaceChips.emplace_back(id, std::move(chip));
            }
        }
        const double end = newTaskButton->center().x - newTaskButton->bounds().size.width / 2 - 10;
        for (const auto &[id, chip] : spaceChips) {
            const double width = chip->fittingWidth();
            // What does not fit is reached through the ones before it closing, or the keyboard's Win+number.
            setHidden(*chip, x + width > end);
            place(*chip, {x, 14, width, 28});
            x += width + 6;
            if (chip->isSelected() != (id == space)) {
                chip->setSelected(id == space);
            }
        }
    }

    void refreshList() {
        const auto &tasks = agent() ? agent()->tasks() : std::vector<AgentTask>{};
        const int64_t now = wallClockMs();
        std::vector<std::pair<std::string, std::shared_ptr<TaskRow>>> next;
        for (const auto &shown : tasks) {
            const auto known = std::ranges::find_if(rows, [&](const auto &row) { return row.first == shown.id; });
            if (known != rows.end()) {
                next.push_back(*known);
                continue;
            }
            auto row = add(TaskRow::create([this, id = shown.id] { agent()->cancel(id); }), list);
            row->onTap([this, id = shown.id] { select(id); });
            next.emplace_back(shown.id, std::move(row));
        }
        for (const auto &[id, row] : rows) {
            if (std::ranges::none_of(next, [&](const auto &kept) { return kept.second == row; })) {
                row->removeFromSuperview();
            }
        }
        rows = std::move(next);
        double y = 8;
        for (size_t index = 0; index < rows.size(); ++index) {
            const auto &[id, row] = rows[index];
            place(*row, {8, y, kSidebar - 16, kRowHeight});
            row->show(tasks[index], now);
            if (row->isSelected() != (id == taskId)) {
                row->setSelected(id == taskId);
            }
            y += kRowHeight + 4;
        }
        list->setContentSize({kSidebar, y + 4});
        setHidden(*emptyListLabel, !rows.empty());
    }

    void refreshPreview(int space) {
        setHidden(*previewCard, space == 0);
        if (space == 0) {
            windowAddress.clear();
            return;
        }
        const auto windows = context.services.hypr->windowsOn(space);
        const auto chosen =
            std::ranges::find_if(windows, [&](const auto *window) { return window->address == windowAddress; });
        if (chosen == windows.end()) {
            windowAddress = windows.empty() ? "" : windows.front()->address;
        } else if (chosen - windows.begin() >= std::ptrdiff_t(kWindowChips)) {
            windowAddress = windows.front()->address;
        }
        setText(*spaceTitle, "Space " + std::to_string(space));
        const auto extra = windows.size() > kWindowChips ? " · +" + std::to_string(windows.size() - kWindowChips) : "";
        setText(*moreWindows, "창 " + std::to_string(windows.size()) + "개" + extra);
        windowAddresses.clear();
        for (size_t index = 0; index < kWindowChips; ++index) {
            auto &chip = *windowChips[index];
            setHidden(chip, index >= windows.size());
            if (index < windows.size()) {
                windowAddresses.push_back(windows[index]->address);
                chip.setTitle(windowTitle(*windows[index]));
                const bool selected = windows.size() > 1 && windows[index]->address == windowAddress;
                if (chip.isSelected() != selected) {
                    chip.setSelected(selected);
                }
            }
        }
    }

    bool isLogOpen() const {
        return logOpen.value_or(preview.space() == 0);
    }

    void refreshDetail(bool hasPreview) {
        const auto *shown = task();
        const double top = hasPreview ? kPreviewTop + kPreviewHeight - kBar + 12 : 14;
        for (const auto &view : std::initializer_list<std::shared_ptr<View>>{
                 promptLabel, statusDot, metaLabel, logCard, transcript
             }) {
            setHidden(*view, !shown);
        }
        const bool running = shown && shown->running();
        setHidden(*stopButton, !running);
        setHidden(*emptyView, shown != nullptr);
        place(*emptyView, {kDetailX, kBar + top + (hasPreview ? 60 : 180), kDetailWidth, 80});
        if (!shown) {
            setHidden(*copyButton, true);
            refreshFollowUp(nullptr);
            return;
        }
        if (shown->outputTruncated && !running && fullRequested != shown->id) {
            fullRequested = shown->id;
            agent()->loadFull(shown->id);
        }

        double end = kDetailWidth;
        setHidden(*copyButton, running || answerText(*shown).empty());
        for (const auto &chip : {stopButton, copyButton}) {
            if (!chip->isHidden()) {
                const double width = chip->fittingWidth();
                end -= width;
                place(*chip, {end, top + 4, width, 30});
                end -= 10;
            }
        }
        setText(*promptLabel, oneLine(shown->prompt));
        place(*promptLabel, {2, top, end - 2, 22});
        statusDot->setColor(statusColor(shown->status));
        place(*statusDot, {3, top + 24 + (18 - StatusDot::kSize) / 2, StatusDot::kSize, StatusDot::kSize});
        std::string meta = activity(*shown) + "   " + engineLane(*shown);
        if (!shown->model.empty()) {
            meta += " · " + shown->model;
        }
        if (!shown->sessionId.empty()) {
            meta += " · 세션 " + shown->sessionId.substr(0, 8);
        }
        setText(*metaLabel, meta);
        place(*metaLabel, {17, top + 24, end - 17, 18});

        double y = top + 52;
        setHidden(*logCard, shown->toolLog.empty());
        if (!shown->toolLog.empty()) {
            const bool opened = isLogOpen();
            logToggle->setTitle("도구 로그 " + std::to_string(shown->toolLog.size()) + "개");
            logToggle->setSymbol(opened ? "chevron.down" : "chevron.right");
            double height = 30;
            setHidden(*logView, !opened);
            if (opened) {
                std::string lines;
                for (const auto &line : shown->toolLog) {
                    lines += (lines.empty() ? "" : "\n") + line;
                }
                // Laid out for its width first, to know how much of it there is.
                place(*logView, {12, 30, kDetailWidth - 18, std::max(16.0, logView->bounds().size.height)});
                logView->layoutIfNeeded();
                logView->show(shown->id, lines, true);
                const double visible = std::clamp(logView->contentHeight(), 16.0, 84.0);
                place(*logView, {12, 30, kDetailWidth - 18, visible});
                height += visible + 8;
            }
            place(*logCard, {0, y, kDetailWidth, height});
            place(*logToggle, {0, 0, kDetailWidth, 30});
            y += height + 10;
        }
        place(*transcript, {2, y, kDetailWidth + 6, std::max(20.0, kFieldTop - kBar - 10 - y)});
        showAnswer();
        refreshFollowUp(shown);
    }

    void showAnswer() {
        if (const auto *shown = task()) {
            transcript->show(shown->id, answerText(*shown), shown->running());
            transcript->setError(shown->error);
        }
    }

    void refreshFollowUp(const AgentTask *shown) {
        const bool running = shown && shown->running();
        const char *hint = pending                                                 ? "작업을 시작하는 중"
                           : running                                               ? "응답이 끝나면 이어서 질문할 수 있어요"
                           : shown && !followUpSession(shown, shown->engine).empty() ? "이어서 질문해 보세요 (Enter 전송)"
                                                                                   : "새 작업으로 질문해 보세요 (Enter 전송)";
        if (!notice.empty()) {
            hint = "보내지 못했어요. 에이전트 데몬을 확인해 주세요";
        }
        if (placeholder != hint) {
            placeholder = hint;
            field->setPlaceholder(hint);
        }
        refreshSendButton();
    }

    void refreshSendButton() {
        const auto *shown = task();
        const bool enabled = !pending && !(shown && shown->running()) && !field->displayText().empty();
        if (sendButton->isEnabled() != enabled) {
            sendButton->setEnabled(enabled);
        }
    }

    std::shared_ptr<View> livePlate;
};

AgentHubPanel::AgentHubPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}

AgentHubPanel::~AgentHubPanel() = default;

void AgentHubPanel::openTask(const std::string &focusTaskId) {
    impl_->open(focusTaskId);
}

void AgentHubPanel::hide() {
    impl_->hide();
}

void AgentHubPanel::setAppearance(bool lightMode) {
    impl_->surface.setAppearance(lightMode);
}

void AgentHubPanel::setVisible(bool visible) {
    visible ? impl_->open({}) : impl_->hide();
}

bool AgentHubPanel::isVisible() const {
    return impl_->surface.isOpen();
}

void AgentHubPanel::shutdown() {
    impl_->disconnect();
}

AgentHubPanel::Snapshot AgentHubPanel::snapshot() const {
    Snapshot result;
    const auto &panel = *impl_;
    result.visible = panel.surface.isOpen();
    result.onScreen = panel.surface.isOnScreen();
    result.taskId = panel.taskId;
    result.spaces = panel.spaces();
    result.previewSpace = panel.preview.space();
    result.previewFrames = panel.previewFrames;
    result.rows = panel.rows.size();
    if (panel.surface.isBuilt()) {
        result.answer = panel.transcript->text();
        result.text = panel.field->text();
        result.preedit = panel.field->preedit();
        result.presents = panel.surface.host()->surface().stats().presents;
    }
    return result;
}

} // namespace os_shell
