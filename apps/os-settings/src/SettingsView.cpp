#include "SettingsView.h"
#include "Pages.h"
#include "Sheets.h"
#include "UiUi/Application/Window.h"
#include "UiUi/Events/Touch.h"
#include "UiUi/VisualEffects/GlassEffect.h"
#include "UiUi/Views/BarButtonItem/BarButtonItem.h"
#include "UiUi/Views/NavigationBar/NavigationBar.h"
#include "UiUi/Views/NavigationItem/NavigationItem.h"
#include <xkbcommon/xkbcommon-keysyms.h>
#include <algorithm>
#include <cmath>

namespace settings {
using namespace uiui;

namespace {
// The pane leaves 12 around itself. The title of the page and the pane's own share one line, 39 from the top.
constexpr double kPaneGap = 12, kPaneRadius = 28, kTitleLine = 39, kRowsTop = 64, kRowHeight = 44;
constexpr double kBarTop = kTitleLine - 22; // the bar centers its contents 22 below its top
constexpr double kButtons = 3 * 36 + 2 * 8 + 2 * 4; // the bar's platter with three items

// The empty part of the top moves the window.
class TitleDrag final : public View {
    public:
    std::function<void(bool)> move;
    void touchesBegan(const Touches &touches, const Event &) override {
        if (!touches.empty() && move) move(touches.front()->tapCount() == 2);
    }
};

// Takes the bar's whole title space and sets the words at the reading column's own margin.
class PageTitle final : public View {
    public:
    explicit PageTitle(std::string text) : text_(std::move(text)) { setUserInteractionEnabled(false); }
    void setUp(double indent, Color ink) {
        indent_ = indent;
        if (!label_) {
            label_ = std::make_shared<Label>();
            label_->setFont(font(type::title));
            label_->setShouldAdaptToMaterials(false);
            label_->setText(text_);
            addSubview(label_);
        }
        label_->setTextColor(ink);
        setNeedsLayout();
    }
    ipr::Size sizeThatFits(ipr::Size room) const override {
        return {std::isfinite(room.width) ? room.width : 300, 44};
    }

    private:
    void layoutSubviews() override {
        const auto size = bounds().size;
        if (label_)
            label_->setFrame({indent_, (size.height - type::title.line) / 2, std::max(0., size.width - indent_),
                              type::title.line});
    }
    std::string text_;
    std::shared_ptr<Label> label_;
    double indent_ = 0;
};
} // namespace

// ---- Navigation ----

class Sidebar final : public ViewController {
    public:
    explicit Sidebar(Model &model) : model_(model) {}
    Section selected = Section::Display;
    std::function<void(Section)> navigate;
    std::function<void(bool)> drag;
    Targets targets;
    Node header() { return glass_->contentView(); }

    private:
    void viewDidLoad() override {
        glass_ = std::make_shared<VisualEffectView>();
        view()->addSubview(glass_);
        const Node pane = glass_->contentView();
        auto handle = std::make_shared<TitleDrag>();
        handle->move = [this](bool twice) { if (drag) drag(twice); };
        handle_ = handle;
        pane->addSubview(handle_);
        title_ = std::make_shared<Label>();
        title_->setText("설정");
        title_->setFont(font(type::title));
        title_->setShouldAdaptToMaterials(false);
        title_->setUserInteractionEnabled(false);
        pane->addSubview(title_);
        rows_ = std::make_shared<ScrollView>();
        rows_->setShowsHorizontalScrollIndicator(false);
        rows_->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
        rows_->setDelaysContentTouches(false);
        rows_->setBounces(false);
        pane->addSubview(rows_);
        for (const auto &entry : kList) {
            const auto section = entry.section;
            auto row = std::make_shared<PressButton>();
            rows_->addSubview(row);
            round(row, 12);
            row->setAction([this, section](const auto &) { if (navigate) navigate(section); });
            buttons_[size_t(section)] = row;
            targets.add("section/" + std::string(infoOf(section).id), row);
        }
        stop_ = std::make_shared<View>();
        stop_->setUserInteractionEnabled(false);
        round(stop_, 2);
        rows_->addSubview(stop_);
    }

    void viewWillLayoutSubviews() override {
        const Theme t(model_.dark());
        const auto size = view()->bounds().size;
        if (size.width < 150 || size.height < 300) return;
        const double w = size.width - 2 * kPaneGap, h = size.height - 2 * kPaneGap;
        glass_->setFrame({kPaneGap, kPaneGap, w, h});
        makeGlass(glass_, GlassEffectStyle::Regular, kPaneRadius, t.dark);
        const bool left = model_.barPrefs().windowControlsCorner == "left";
        handle_->setFrame({0, 0, w, kRowsTop});
        // The window's own buttons take the corner when they are kept on the left
        title_->setFrame({24, kTitleLine - kPaneGap - 16, w - 48, type::title.line});
        title_->setTextAlignment(left ? TextAlignment::Right : TextAlignment::Left);
        title_->setTextColor(t.ink);
        rows_->setFrame({0, kRowsTop, w, h - kRowsTop - kPaneGap});
        rows_->setContentSize({w, kList.size() * kRowHeight});
        double y = 0;
        for (const auto &entry : kList) {
            const auto &info = infoOf(entry.section);
            const auto &row = buttons_[size_t(entry.section)];
            const bool active = selected == entry.section;
            // Symbol at 24, name at 56 of the pane
            row->setFrame({12, y + 2, w - 24, kRowHeight - 4});
            row->setContent(info.title, active ? type::chosen : type::control, t.ink, symbol(info.symbol), 12, 12, true);
            const auto image = row->currentImage();
            const double drawn = image ? image->size().width : 20;
            auto config = *row->configuration();
            config.contentInsets.left = 22 - drawn / 2;
            config.imagePadding = 22 - drawn / 2;
            row->setConfiguration(config);
            row->setFills(active ? t.point.withAlphaComponent(.07f) : t.none(),
                          active ? t.point.withAlphaComponent(.095f) : t.hover(),
                          active ? t.point.withAlphaComponent(.12f) : t.press());
            row->imageView()->setTintColor(active ? t.point : t.ink);
            if (active) placeStop(row, info.title, t);
            y += kRowHeight;
        }
        if (shown_ != selected) {
            shown_ = selected;
            rows_->scrollRectToVisible(frameOf(*buttons_[size_t(selected)]));
        }
    }

    // One full stop after the name that is open: 6 past the last stroke, 2 above the baseline.
    void placeStop(const std::shared_ptr<PressButton> &row, const std::string &name, const Theme &t) {
        row->layoutIfNeeded();
        const auto words = row->titleLabel();
        const auto origin = words->convertPointToView({0, 0}, rows_).value_or(ipr::Point{});
        const auto natural = words->intrinsicContentSize();
        const double scale = std::max(1., traitCollection().displayScale);
        const double baseline = origin.y + (words->bounds().size.height - natural.height) / 2 +
                                words->firstBaselineOffsetFromTop();
        const double end = origin.x + textWidth(name, type::chosen);
        const auto snap = [scale](double value) { return std::round(value * scale) / scale; };
        stop_->setFrame({snap(end + 4), snap(baseline - 4), 4, 4});
        stop_->setBackgroundColor(t.point);
        // Without room for it, it is the first thing to go
        stop_->setHidden(end + 8 > view()->bounds().size.width - 2 * kPaneGap - 24);
    }

    Model &model_;
    std::shared_ptr<VisualEffectView> glass_;
    std::shared_ptr<Label> title_;
    std::shared_ptr<ScrollView> rows_;
    std::array<std::shared_ptr<PressButton>, kList.size()> buttons_;
    Node handle_, stop_;
    std::optional<Section> shown_;
};

// ---- Window ----

std::shared_ptr<SettingsView> SettingsView::create(Model &model, Section section) {
    auto root = std::make_shared<SettingsView>(model);
    TraitCollection traits;
    traits.horizontalSizeClass = UserInterfaceSizeClass::Regular;
    traits.verticalSizeClass = UserInterfaceSizeClass::Regular;
    root->setTraitOverrides(traits);
    root->current_ = section;
    const auto weak = std::weak_ptr(root);
    root->rail_ = std::make_shared<Sidebar>(model);
    root->rail_->selected = section;
    root->rail_->navigate = [weak](Section next) { if (auto window = weak.lock()) window->show(next); };
    for (auto &button : root->windowButtons_) button = std::make_shared<PressButton>();
    root->setViewController(root->rail_, Column::Primary);
    root->navigationController(Column::Primary)->setNavigationBarHidden(true);
    root->page_ = root->makePage(section);
    auto detail = std::make_shared<NavigationController>();
    detail->setAdditionalSafeAreaInsets({kBarTop, 0, 0, 0});
    detail->setViewControllers({root->page_});
    root->setViewController(detail, Column::Secondary);
    return root;
}

std::shared_ptr<Page> SettingsView::makePage(Section section) {
    Page::Host host;
    host.scan = [this](auto kind, auto label) { startScan(kind, std::move(label)); };
    host.ask = [this](auto question, auto verb, auto apply) { ask(std::move(question), std::move(verb), std::move(apply)); };
    host.pickBrightness = [this] { pickBrightness(); };
    auto page = std::make_shared<Page>(model_, section, std::move(host));
    page->navigationItem()->setTitleView(std::make_shared<PageTitle>(infoOf(section).title));
    return page;
}

void SettingsView::viewDidLoad() {
    SplitViewController::viewDidLoad();
    paper_ = std::make_shared<ImageView>();
    paper_->setUserInteractionEnabled(false);
    paper_->setContentGravity(ipr::ContentGravity::Resize);
    view()->insertSubview(paper_, 0);
    const auto move = [this](bool twice) {
        if (twice) toggleMaximize();
        else if (host_) host_->surface().startMove();
    };
    rail_->drag = move;
    auto drag = std::make_shared<TitleDrag>();
    drag->move = move;
    drag_ = drag;
    view()->addSubview(drag_);
}

void SettingsView::attach(LinuxHost &host, Action close) {
    host_ = &host;
    close_ = std::move(close);
    const std::array<Action, 3> actions{[this] { if (host_) host_->surface().minimize(); }, [this] { toggleMaximize(); },
                                        [this] { if (close_) close_(); }};
    for (size_t i = 0; i < 3; ++i)
        windowButtons_[i]->setAction([action = actions[i]](const auto &) { action(); });
    refresh();
}

void SettingsView::viewWillLayoutSubviews() {
    SplitViewController::viewWillLayoutSubviews();
    const Theme t(model_.dark());
    const auto size = view()->bounds().size;
    const double column = primaryColumnWidth();
    view()->setBackgroundColor(t.paper);
    if (!(paperSize_ == size) || paperDark_ != t.dark) {
        paperSize_ = size;
        paperDark_ = t.dark;
        paper_->setImage(backdrop(size, column, t.dark));
    }
    paper_->setFrame(view()->bounds());
    layoutWindowButtons();
}

void SettingsView::layoutWindowButtons() {
    const Theme t(model_.dark());
    const auto size = view()->bounds().size;
    const double column = primaryColumnWidth(), margin = Page::marginFor(size.width - column);
    const bool left = model_.barPrefs().windowControlsCorner == "left";
    const auto detail = navigationController(Column::Secondary);
    const auto item = page_->navigationItem();
    // The bar keeps a margin of its own; the column's is wider, on both sides
    const double own = detail->systemMinimumLayoutMargins().trailing;
    detail->setAdditionalSafeAreaInsets({kBarTop, 0, 0, std::max(0., margin - own)});
    if (auto title = std::dynamic_pointer_cast<PageTitle>(item->titleView())) title->setUp(margin - own, t.ink);

    const std::array<const char *, 3> symbols{
        "minus", host_ && host_->surface().isMaximized() ? "square.on.square" : "square", "xmark"};
    for (size_t i = 0; i < 3; ++i) {
        windowButtons_[i]->setBounds({0, 0, 36, 36});
        round(windowButtons_[i], 18);
        windowButtons_[i]->setContent("", type::label, t.ink, symbol(symbols[i], 14));
        windowButtons_[i]->setFills(t.none(), t.hover(), t.press());
    }
    if (left) {
        item->setRightBarButtonItems({});
        const std::array<size_t, 3> order{2, 0, 1};
        for (size_t i = 0; i < 3; ++i) {
            auto &button = windowButtons_[order[i]];
            if (button->superview() != rail_->header()) rail_->header()->addSubview(button);
            button->setFrame({14 + i * 40., kTitleLine - kPaneGap - 18, 36, 36});
        }
        drag_->setFrame({column, 0, size.width - column, kBarTop + 54});
        return;
    }
    if (item->rightBarButtonItems().empty()) {
        std::vector<std::shared_ptr<BarButtonItem>> items; // from the outside in
        for (size_t i : {2, 1, 0}) {
            if (windowButtons_[i]->superview() == rail_->header()) windowButtons_[i]->removeFromSuperview();
            auto button = std::make_shared<BarButtonItem>();
            button->setCustomView(windowButtons_[i]);
            items.push_back(button);
        }
        item->setRightBarButtonItems(items);
    }
    drag_->setFrame({column, 0, size.width - column - margin - kButtons - 4, kBarTop + 54});
}

void SettingsView::toggleMaximize() {
    if (host_) host_->surface().setMaximized(!host_->surface().isMaximized());
}

void SettingsView::show(Section section) {
    closeOverlays();
    if (current_ == section) return;
    page_->hide();
    page_->navigationItem()->setRightBarButtonItems({});
    current_ = section;
    model_.enter(section);
    rail_->selected = section;
    page_ = makePage(section);
    // Before the page is laid out for the first time, so it never appears without them
    layoutWindowButtons();
    showDetailViewController(page_);
    if (rail_->isViewLoaded()) rail_->view()->setNeedsLayout();
    view()->setNeedsLayout();
}

void SettingsView::refresh() {
    if (host_) host_->setAppearance(model_.dark() ? UserInterfaceStyle::Dark : UserInterfaceStyle::Light);
    if (isViewLoaded()) view()->setNeedsLayout();
    if (rail_->isViewLoaded()) rail_->view()->setNeedsLayout();
    page_->refresh();
    if (studio_ && studio_->isViewLoaded()) studio_->view()->setNeedsLayout();
    if (brightness_ && brightness_->isViewLoaded()) brightness_->view()->setNeedsLayout();
}

// ---- Over the window ----

void SettingsView::startScan(LumenIdScan::Kind kind, std::string label) {
    scanLabel_ = std::move(label);
    model_.startScan(kind, scanLabel_);
    updateScan();
}

void SettingsView::updateScan() {
    if (!model_.scan.open()) {
        if (!studio_) return;
        studio_->stop();
        if (studio_->isBeingPresented() || studio_->isBeingDismissed()) return;
        studio_->dismiss(true, [weak = std::weak_ptr(self())](bool) {
            if (auto owner = weak.lock()) {
                owner->studio_.reset();
                if (owner->model_.scan.open()) owner->updateScan();
            }
        });
        return;
    }
    if (!studio_) {
        studio_ = std::make_shared<LumenIdStudio>(model_, [this] { model_.startScan(model_.scan.kind, scanLabel_); },
                                                  [this] { model_.closeScan(); });
        present(studio_, true, [weak = std::weak_ptr(self())](bool completed) {
            if (auto owner = weak.lock(); owner && completed && !owner->model_.scan.open()) owner->updateScan();
        });
    }
    if (!studio_->isBeingDismissed()) studio_->refresh();
}

void SettingsView::ask(std::string question, std::string verb, Action apply) {
    if (question_ || presentedViewController()) return;
    // The SDK sets a message under a title in a fainter ink, and a destructive verb in a red that misses 4.5 to 1 on
    // light glass. A message of its own and a plain verb are both set in full ink.
    question_ = AlertController::create("", std::move(question));
    const auto weak = std::weak_ptr(self());
    const auto done = [weak](Action then) {
        return [weak, then](AlertAction &) {
            if (auto owner = weak.lock()) owner->question_.reset();
            if (then) then();
        };
    };
    question_->addAction(AlertAction::create("취소", AlertAction::Style::Cancel, done({})));
    question_->addAction(AlertAction::create(std::move(verb), AlertAction::Style::Default, done(std::move(apply))));
    present(question_);
}

void SettingsView::pickBrightness() {
    if (brightness_ || presentedViewController()) return;
    brightness_ = std::make_shared<BrightnessSheet>(model_, [this] { closeOverlays(); });
    present(brightness_);
}

void SettingsView::closeOverlays() {
    if (model_.scan.open()) model_.closeScan();
    if (brightness_ && !brightness_->isBeingDismissed())
        brightness_->dismiss(true, [weak = std::weak_ptr(self())](bool) {
            if (auto owner = weak.lock()) owner->brightness_.reset();
        });
    if (question_ && !question_->isBeingDismissed())
        question_->dismiss(true, [weak = std::weak_ptr(self())](bool) {
            if (auto owner = weak.lock()) owner->question_.reset();
        });
}

void SettingsView::printTargets() const {
    if (!host_) return;
    const auto &window = host_->contentWindow();
    if (question_) {
        // By the words on them, wherever the SDK has put them
        Targets answers;
        const std::function<void(const Node &)> look = [&](const Node &view) {
            if (auto label = std::dynamic_pointer_cast<Label>(view))
                for (const auto &action : question_->actions())
                    if (label->text() == action->title()) answers.add("물음/" + action->title(), label);
            for (const auto &child : view->subviews()) look(child);
        };
        look(question_->view());
        answers.print(window);
        return;
    }
    if (studio_ && model_.scan.open()) return studio_->printTargets(window);
    if (brightness_) return brightness_->printTargets(window);
    Targets own;
    own.add("minimize", windowButtons_[0]);
    own.add("maximize", windowButtons_[1]);
    own.add("close", windowButtons_[2]);
    own.print(window);
    rail_->targets.print(window);
    page_->printTargets(window);
}

bool SettingsView::handleKey(const wayland::KeyInput &key) {
    if (!key.pressed) return false;
    const auto code = key.keysym;
    const bool overlay = studio_ || brightness_ || question_;
    if ((key.modifiers & wayland::ModifierControl) && (code == XKB_KEY_w || code == XKB_KEY_W)) {
        if (close_) close_();
        return true;
    }
    if (code == XKB_KEY_Escape) {
        if (overlay) closeOverlays();
        else if (close_) close_();
        return true;
    }
    // A question is answered by its safe side unless a verb is chosen
    if (question_) {
        if (code == XKB_KEY_Return || code == XKB_KEY_KP_Enter) closeOverlays();
        return true;
    }
    const auto sheet = studio_ ? std::static_pointer_cast<Sheet>(studio_) : brightness_;
    if (code == XKB_KEY_Tab || code == XKB_KEY_ISO_Left_Tab) {
        const int step = code == XKB_KEY_ISO_Left_Tab || (key.modifiers & wayland::ModifierShift) ? -1 : 1;
        if (sheet) sheet->moveFocus(step);
        else page_->moveFocus(step);
        return true;
    }
    std::optional<Form::Key> use;
    if (code == XKB_KEY_space || code == XKB_KEY_Return || code == XKB_KEY_KP_Enter) use = Form::Key::Press;
    if (code == XKB_KEY_Left) use = Form::Key::Less;
    if (code == XKB_KEY_Right) use = Form::Key::More;
    if (use) return (sheet ? sheet->useFocus(*use) : page_->useFocus(*use)) || overlay;
    if (overlay) return true;
    if (code == XKB_KEY_Up || code == XKB_KEY_Down) {
        show(sectionAfter(current_, code == XKB_KEY_Up ? -1 : 1));
        return true;
    }
    if (code == XKB_KEY_Page_Down || code == XKB_KEY_Page_Up || code == XKB_KEY_Home || code == XKB_KEY_End) {
        page_->scrollBy(code == XKB_KEY_Page_Down ? 320 : code == XKB_KEY_Page_Up ? -320 :
                        code == XKB_KEY_Home ? -1.e6 : 1.e6);
        return true;
    }
    return false;
}
} // namespace settings
