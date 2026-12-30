#include "SettingsView.h"
#include "UiUi/VisualEffects/GlassEffect.h"
#include <algorithm>
#include <cmath>

using namespace uiui;

namespace {
constexpr double kMargin = 8;       // around the sidebar
constexpr double kSidebar = 220;
constexpr double kHeader = 76;
constexpr double kPageInset = 22;
constexpr double kPageWidth = 760;  // wider windows center the page
constexpr double kClose = 28;
} // namespace

class SettingsView::SidebarItem final : public Control {
    public:
    static std::shared_ptr<SidebarItem> create(const SectionInfo &info, std::function<void()> action) {
        auto item = std::make_shared<SidebarItem>();
        item->icon_ = std::make_shared<ImageView>(symbol(info.symbol, 15));
        item->icon_->setUserInteractionEnabled(false);
        item->label_ = makeLabel(info.title, 13.5, FontWeight::Medium, theme::ink());
        item->addSubview(item->icon_);
        item->addSubview(item->label_);
        item->layer()->setCornerRadius(10);
        item->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
        item->addAction([action = std::move(action)](const std::shared_ptr<Control> &) { action(); }, ControlEvent::TouchDown);
        item->hover_ = HoverTracker::attach(*item, [raw = item.get()](bool over) {
            raw->hovered_ = over;
            raw->stateDidChange();
        });
        item->stateDidChange();
        return item;
    }

    protected:
    void stateDidChange() override {
        Control::stateDidChange();
        setBackgroundColor(isSelected() ? theme::fillHover() : hovered_ ? theme::fill() : Color::clear());
        icon_->setTintColor(isSelected() ? theme::accent() : theme::inkMuted());
        label_->setFont(Font::systemFont(13.5, isSelected() ? FontWeight::Semibold : FontWeight::Medium));
    }

    void layoutSubviews() override {
        const auto size = bounds().size;
        const auto icon = icon_->sizeThatFits({});
        icon_->setFrame(snapped(ipr::Rect{22 - icon.width / 2, (size.height - icon.height) / 2, icon.width, icon.height}));
        label_->setFrame(snapped(ipr::Rect{42, 0, size.width - 48, size.height}));
    }

    private:
    std::shared_ptr<ImageView> icon_;
    std::shared_ptr<Label> label_;
    std::shared_ptr<HoverTracker> hover_;
    bool hovered_ = false;
};

// The empty parts at the top move the window, like a title bar.
class SettingsView::DragArea final : public View {
    public:
    std::function<void()> begin;
    void touchesBegan(const Touches &, const Event &) override {
        if (begin) begin();
    }
};

class SettingsView::ScrollObserver final : public ScrollViewDelegate {
    public:
    explicit ScrollObserver(SettingsView &view) : view_(view) {}
    void scrollViewDidScroll(ScrollView &) override { view_.updateScrollEdge(); }

    private:
    SettingsView &view_;
};

std::shared_ptr<SettingsView> SettingsView::create(Model &model, Section section, Actions actions) {
    auto view = std::make_shared<SettingsView>();
    auto *raw = view.get();
    view->model_ = &model;
    view->section_ = section;
    view->setBackgroundColor(theme::window());

    view->scroll_ = std::make_shared<ScrollView>();
    view->scroll_->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
    view->scroll_->setClipsToBounds(true);
    view->observer_ = std::make_shared<ScrollObserver>(*view);
    view->scroll_->setDelegate(view->observer_);
    view->addSubview(view->scroll_);

    view->dragArea_ = std::make_shared<DragArea>();
    view->dragArea_->begin = actions.move;
    view->addSubview(view->dragArea_);
    view->title_ = makeLabel("", 20, FontWeight::Bold, theme::ink());
    view->subtitle_ = makeLabel("", 12.5, FontWeight::Regular, theme::inkMuted());
    view->addSubview(view->title_);
    view->addSubview(view->subtitle_);
    view->edge_ = std::make_shared<View>();
    view->edge_->setUserInteractionEnabled(false);
    view->edge_->setBackgroundColor(theme::hairline());
    view->edge_->setAlpha(0);
    view->addSubview(view->edge_);

    view->close_ = std::make_shared<Button>(ButtonType::System);
    view->close_->setImage(symbol("xmark", 11, ImageSymbolWeight::Bold));
    view->close_->setTintColor(theme::inkMuted());
    view->close_->setBackgroundColor(theme::fill());
    view->close_->layer()->setCornerRadius(kClose / 2);
    view->close_->addAction([close = actions.close](const std::shared_ptr<Control> &) { close(); }, ControlEvent::TouchUpInside);
    view->closeHover_ = HoverTracker::attach(*view->close_, [raw](bool over) {
        raw->close_->setBackgroundColor(over ? theme::fillHover() : theme::fill());
    });
    view->addSubview(view->close_);

    view->sidebar_ = std::make_shared<VisualEffectView>(GlassEffect::effectWithStyle(GlassEffectStyle::Regular));
    view->sidebar_->setContinuousCornerRadius(18);
    view->addSubview(view->sidebar_);
    const auto &content = view->sidebar_->contentView();
    content->setBackgroundColor(theme::sidebar());
    content->layer()->setCornerRadius(18);
    content->layer()->setCornerCurve(ipr::CornerCurve::Continuous);
    view->sidebarDragArea_ = std::make_shared<DragArea>();
    view->sidebarDragArea_->begin = actions.move;
    content->addSubview(view->sidebarDragArea_);
    view->name_ = makeLabel("설정", 22, FontWeight::Bold, theme::ink());
    content->addSubview(view->name_);
    for (size_t index = 0; index < kSections.size(); ++index) {
        view->items_[index] = SidebarItem::create(kSections[index], [raw, index] { raw->show(kSections[index].section); });
        content->addSubview(view->items_[index]);
    }
    view->hint_ = makeLabel("↑↓ 이동 · Esc 닫기", 11.5, FontWeight::Regular, theme::inkMuted());
    content->addSubview(view->hint_);

    model.enter(section, /*initial=*/true);
    view->show(section);
    return view;
}

void SettingsView::show(Section section) {
    if (page_ && section == section_) return;
    const bool animated = page_ != nullptr;
    section_ = section;
    const auto &info = infoOf(section);
    title_->setText(info.title);
    subtitle_->setText(info.subtitle);
    for (size_t index = 0; index < items_.size(); ++index) items_[index]->setSelected(kSections[index].section == section);
    if (page_) {
        page_->removeFromSuperview();
        model_->enter(section);
    }
    page_ = makePage(section, *model_);
    scroll_->addSubview(page_);
    scroll_->setContentOffset({0, 0});
    setNeedsLayout();
    if (animated) {
        layoutIfNeeded();
        page_->setAlpha(0);
        View::animate(0.18, [page = page_] { page->setAlpha(1); });
    }
}

void SettingsView::refresh() {
    page_->refresh();
    setNeedsLayout();
}

void SettingsView::scrollBy(double points) {
    const double limit = std::max(0.0, scroll_->maximumContentOffset().y);
    scroll_->setContentOffset({0, std::clamp(scroll_->contentOffset().y + points, 0.0, limit)}, true);
}

void SettingsView::updateScrollEdge() {
    edge_->setAlpha(std::clamp(scroll_->contentOffset().y / 12, 0.0, 1.0));
}

std::vector<Row::Target> SettingsView::targets() {
    layoutIfNeeded();
    auto result = page_->targets(shared_from_this());
    const auto add = [&](const std::string &name, View &view) {
        const auto size = view.bounds().size;
        if (const auto point = view.convertPointToView({size.width / 2, size.height / 2}, shared_from_this())) {
            result.push_back({name, *point});
        }
    };
    for (size_t index = 0; index < items_.size(); ++index) add(std::string("section/") + kSections[index].id, *items_[index]);
    add("close", *close_);
    return result;
}

void SettingsView::layoutSubviews() {
    setPixelScale(traitCollection().displayScale);
    const auto size = bounds().size;
    sidebar_->setFrame(snapped(ipr::Rect{kMargin, kMargin, kSidebar, size.height - 2 * kMargin}));
    const double inner = sidebar_->bounds().size.height;
    sidebarDragArea_->setFrame(snapped(ipr::Rect{0, 0, kSidebar, 60}));
    name_->setFrame(snapped(ipr::Rect{18, 18, kSidebar - 36, 28}));
    for (size_t index = 0; index < items_.size(); ++index) {
        items_[index]->setFrame(snapped(ipr::Rect{10, 62 + double(index) * 40, kSidebar - 20, 36}));
    }
    hint_->setFrame(snapped(ipr::Rect{18, inner - 34, kSidebar - 36, 16}));

    const double left = kMargin + kSidebar;
    const double pane = size.width - left;
    const double width = std::min(pane - 2 * kPageInset, kPageWidth);
    const double inset = std::round((pane - width) / 2);
    dragArea_->setFrame(snapped(ipr::Rect{left, 0, pane, kHeader}));
    title_->setFrame(snapped(ipr::Rect{left + inset + 2, 20, width - kClose - 16, 26}));
    subtitle_->setFrame(snapped(ipr::Rect{left + inset + 2, 47, width - kClose - 16, 17}));
    close_->setFrame(snapped(ipr::Rect{size.width - kClose - 16, 18, kClose, kClose}));
    edge_->setFrame(snapped(ipr::Rect{left + kMargin, kHeader, pane - kMargin, hairlineWidth()}));
    scroll_->setFrame(snapped(ipr::Rect{left, kHeader, pane, size.height - kHeader}));
    const double height = page_->heightFor(width);
    page_->setFrame(snapped(ipr::Rect{inset, 0, width, height}));
    scroll_->setContentSize({pane, height});
}
