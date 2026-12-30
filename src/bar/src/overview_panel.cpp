#include "os_shell/bar/overview_panel.hpp"

#include "UiUi/Views/ScrollView/ScrollView.h"
#include "ui.hpp"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace os_shell::bar {

using namespace uiui;
using os_services::HyprWindow;
using os_services::kUserWorkspaces;
using ui::Button;
using ui::IconView;
using ui::Pressable;
namespace color = ui::color;

namespace {
constexpr double kEnter = 0.2, kLeave = 0.11;
constexpr double kMargin = 28;     // from the screen to the sheet
constexpr double kInset = 24;      // from the sheet to what is on it
constexpr double kRadius = 30;
constexpr double kStrip = 50;      // height of the workspace buttons
constexpr double kSpaceWidth = 118;
constexpr double kFooter = 34;
constexpr double kGap = 16;
constexpr double kChrome = 54;     // below a card's preview
constexpr double kPreviewInset = 8;
constexpr double kAspect = 0.6;
constexpr double kMove = 24;       // the buttons that move a window

RectD centeredIn(double width, double height, double itemWidth, double itemHeight) {
    return {ui::snap((width - itemWidth) / 2), ui::snap((height - itemHeight) / 2), itemWidth, itemHeight};
}

struct Badge {
    std::shared_ptr<View> plate = ui::plate(8, color::sheetWell());
    std::shared_ptr<Label> label = ui::label("", 10.5, FontWeight::Semibold, color::ink());
    Badge() { plate->addSubview(label); }
    double width() const { return label->text().empty() ? 0 : ui::textWidth(*label) + 14; }
    void put(double x, double y) {
        plate->setHidden(label->text().empty());
        ui::place(*plate, {ui::snap(x), ui::snap(y), std::max(1.0, width()), 17});
        ui::place(*label, {0, 0, std::max(1.0, width()), 17});
    }
};

// One window: its picture, whose it is and where, and what can be done with it
class Card final : public Pressable {
    public:
    Card() : Pressable(18) {
        setResting(color::subtle());
        preview_->layer()->setClipToBounds(true);
        for (const std::shared_ptr<View> &view : std::initializer_list<std::shared_ptr<View>>{
                 preview_, icon_, title_, detail_, space_.plate, state_.plate, outline_}) {
            content()->addSubview(view);
        }
        fallback_->setAlpha(1);
        preview_->addSubview(fallback_);
        preview_->addSubview(picture_);
        picture_->setAlpha(0);
        outline_->setAlpha(0);
        outline_->setColor(color::accent());
    }

    std::string address;
    HyprWindow window;
    std::shared_ptr<Pressable> closeButton;
    std::shared_ptr<View> movePlate = ui::plate(11, color::floating());
    std::array<std::shared_ptr<Pressable>, kUserWorkspaces> moveButtons;
    std::array<std::shared_ptr<Label>, kUserWorkspaces> moveLabels;

    void show(const HyprWindow &next, const ShellContext &context,
              const std::function<std::shared_ptr<const Image>(std::string_view, double)> &iconFor) {
        const bool other = window.appClass != next.appClass || address.empty();
        address = next.address;
        window = next;
        ui::setText(*title_, next.title.empty() ? next.appClass.empty() ? "제목 없음" : next.appClass : next.title);
        ui::setText(*detail_, next.appClass);
        ui::setText(*space_.label, workspaceBadge(next));
        const os_services::HyprMonitor *monitor = nullptr;
        if (context.services.hypr) {
            for (const auto &candidate : context.services.hypr->monitors()) {
                monitor = candidate.id == next.monitor ? &candidate : monitor;
            }
        }
        ui::setText(*state_.label, stateBadge(next, monitor));
        if (other) {
            for (const auto &[view, points] : {std::pair{icon_, 26.0}, std::pair{fallback_, 56.0}}) {
                if (auto image = iconFor(next.appClass, points)) {
                    view->setPicture(image);
                } else {
                    view->setSymbol("macwindow", points * 0.7);
                    view->setTint(color::sheetMuted());
                }
            }
        }
        for (int id = 1; id <= kUserWorkspaces; ++id) {
            const bool here = next.workspaceId == id;
            moveLabels[size_t(id - 1)]->setTextColor(here ? color::onAccent() : color::ink());
            moveButtons[size_t(id - 1)]->setResting(here ? color::accent() : color::clear());
        }
        setNeedsLayout();
    }

    void setPicture(const os_services::ImagePtr &image) {
        if (auto picture = ui::toImage(image, ui::displayScale())) {
            picture_->setPicture(picture);
            View::animate(0.16, [this] {
                picture_->setAlpha(1);
                fallback_->setAlpha(0);
            });
        }
    }

    void clearImages() {
        picture_->setPicture(nullptr);
        icon_->setPicture(nullptr);
        fallback_->setPicture(nullptr);
    }

    void setSelected(bool selected) {
        if (std::exchange(selected_, selected) != selected) {
            appearanceDidChange();
        }
    }
    void appearanceDidChange() override {
        const bool on = selected_;
        if (std::exchange(lit_, on) == on) {
            return;
        }
        View::animate(0.12, [&] {
            outline_->setAlpha(on ? 1 : 0);
            closeButton->setAlpha(on ? 1 : 0);
            movePlate->setAlpha(on ? 1 : 0);
        });
        closeButton->setUserInteractionEnabled(on);
        movePlate->setUserInteractionEnabled(on);
    }

    protected:
    void layoutSubviews() override {
        Pressable::layoutSubviews();
        const auto size = bounds().size;
        const double width = size.width - 2 * kPreviewInset, height = size.height - kChrome - kPreviewInset;
        ui::place(*preview_, {kPreviewInset, kPreviewInset, width, height});
        ui::place(*picture_, {0, 0, width, height});
        ui::place(*fallback_, centeredIn(width, height, 56, 56));
        ui::place(*outline_, {0, 0, size.width, size.height});
        const double top = kPreviewInset + height;
        ui::place(*icon_, {14, ui::snap(top + (kChrome - 26) / 2), 26, 26});
        double right = size.width - 12;
        for (Badge *badge : {&space_, &state_}) {
            right -= badge->width();
            badge->put(right, top + (kChrome - 17) / 2);
            right -= badge->width() > 0 ? 5 : 0;
        }
        const double text = std::max(0.0, right - 6 - 48);
        ui::place(*title_, {48, ui::snap(top + kChrome / 2 - 17), text, 17});
        ui::place(*detail_, {48, ui::snap(top + kChrome / 2 + 1), text, 15});
        ui::place(*closeButton, {size.width - kPreviewInset - 34, kPreviewInset + 6, 28, 28});
        const double strip = kUserWorkspaces * kMove + 6;
        ui::place(*movePlate, {ui::snap((size.width - strip) / 2), top - kMove - 14, strip, kMove + 6});
        for (int index = 0; index < kUserWorkspaces; ++index) {
            ui::place(*moveButtons[size_t(index)], {3 + index * kMove, 3, kMove, kMove});
            ui::place(*moveLabels[size_t(index)], {0, 0, kMove, kMove});
        }
    }

    private:
    std::shared_ptr<View> preview_ = ui::plate(12, color::subtle());
    std::shared_ptr<IconView> icon_ = IconView::create(), fallback_ = IconView::create(),
                              picture_ = IconView::create();
    std::shared_ptr<Label> title_ = ui::label("", 13, FontWeight::Semibold, color::ink(), TextAlignment::Left);
    std::shared_ptr<Label> detail_ = ui::label("", 11, FontWeight::Medium, color::sheetMuted(), TextAlignment::Left);
    Badge space_, state_;
    std::shared_ptr<ui::OutlineView> outline_ = std::make_shared<ui::OutlineView>(18, 2);
    bool selected_ = false, lit_ = false;
};
} // namespace

struct OverviewPanel::Impl {
    Impl(OverviewPanel &panel, ShellContext &shell)
        : owner(panel), context(shell), later(shell.app.loop()), overlay(shell, "os-overview") {
        overlay.setTrimAfterEnter(true);
        overlay.onWillHide = [this] { clearCards(); };
        overlay.onHidden = [this] { notify(false); };
    }

    struct Space {
        std::shared_ptr<Pressable> view;
        std::shared_ptr<Label> number, count;
    };
    struct Scope {
        std::shared_ptr<Pressable> view;
        std::shared_ptr<Label> label;
    };

    OverviewPanel &owner;
    ShellContext &context;
    ui::Later later;
    ui::Overlay overlay;
    bool built = false;
    std::shared_ptr<VisualEffectView> sheet;
    std::vector<Space> spaces;
    std::shared_ptr<View> scopePlate;
    std::vector<Scope> scopes;
    std::shared_ptr<Label> total;
    std::shared_ptr<Label> footer;
    std::shared_ptr<Label> empty;
    std::shared_ptr<ScrollView> grid;
    std::vector<std::shared_ptr<Card>> cards;
    std::map<std::pair<std::string, int>, std::shared_ptr<const Image>> iconCache;
    GridFit fit;
    bool all = true, announced = false, syncPosted = false;
    std::string selected; // address
    std::optional<PointD> pointerStart;
    RectD place; // of the sheet
    uint64_t generation = 0; // of what the previews on their way belong to
    ui::Connections updates; // while open

    void ensureBuilt() {
        if (built) {
            return;
        }
        built = true;
        sheet = ui::glass(kRadius, false, GlassEffectStyle::Regular);
        scopePlate = ui::plate(12, color::sheetWell());
        total = ui::label("", 12.5, FontWeight::Medium, color::sheetMuted(), TextAlignment::Right);
        footer = ui::label(
            "화살표 이동   ·   Enter 열기   ·   Delete 닫기   ·   Shift+1–5 공간으로 보내기   ·   Tab 범위 전환   ·   Esc", 11.5,
            FontWeight::Medium, color::sheetMuted()
        );
        empty = ui::label("이 공간은 비어 있어요", 16, FontWeight::Semibold, color::sheetSecondary());
        grid = std::make_shared<ScrollView>();

        const auto root = overlay.root();
        root->addSubview(sheet);
        overlay.setGlassProfile(sheet, wayland::GlassProfile::Regular);
        const auto &content = sheet->contentView();
        content->setBackgroundColor(color::sheetVeil());
        ui::setRadius(*content, kRadius);
        for (int id = 1; id <= kUserWorkspaces; ++id) {
            auto view = Pressable::create(14.0);
            Space space{view, ui::label(std::to_string(id), 17, FontWeight::Bold, color::ink()),
                        ui::label("", 11.5, FontWeight::Medium, color::sheetMuted(), TextAlignment::Left)};
            view->content()->addSubview(space.number);
            view->content()->addSubview(space.count);
            view->onTap = [this, id](Button) { later.run([this, id] { switchTo(id); }); };
            content->addSubview(view);
            spaces.push_back(std::move(space));
        }
        content->addSubview(scopePlate);
        for (const bool allScope : {true, false}) {
            auto view = Pressable::create(9.0);
            auto text = ui::label(allScope ? "전체 공간" : "현재 공간", 12.5, FontWeight::Semibold, color::ink());
            view->content()->addSubview(text);
            view->onTap = [this, allScope](Button) { later.run([this, allScope] { setScope(allScope); }); };
            scopePlate->addSubview(view);
            scopes.push_back({view, text});
        }
        scopePlate->setUserInteractionEnabled(true);
        for (const std::shared_ptr<View> &view : std::initializer_list<std::shared_ptr<View>>{total, grid, footer, empty}) {
            content->addSubview(view);
        }
        root->onBackgroundTap = [this](Button, PointD) { later.run([this] { finish({}); }); };
        root->onLayout = [this] { layout(false); };
        root->onPointerMove = [this](PointD at) { point(at); };
        overlay.setKeyHandler([this](const wayland::KeyInput &event) {
            key(event);
            return true;
        });
    }

    void clearCards() {
        for (const auto &card : cards) {
            card->clearImages();
            card->removeFromSuperview();
        }
        cards.clear();
        iconCache.clear();
        ++generation;
        updates.clear();
    }

    void notify(bool open) {
        if (std::exchange(announced, open) != open && owner.onOpenChanged) {
            owner.onOpenChanged(open);
        }
    }

    void open(bool allWorkspaces) {
        ensureBuilt();
        all = allWorkspaces;
        const auto *hypr = context.services.hypr;
        const auto *active = hypr ? hypr->activeWindow() : nullptr;
        selected = active ? active->address : "";
        pointerStart.reset();
        const auto output = ui::outputInfo(context.app, ui::focusedOutput(context));
        const SizeD size = ui::sizeOf(output);
        overlay.setAppearance(context.uiStyle());
        View::performWithoutAnimation([&] {
            sheet->setTransform(ipr::Transform3D::identity);
            place = sheetFrame(size);
            ui::place(*sheet, place);
            grid->setContentOffset({0, 0});
        });
        sync();
        const ipr::Point rest{place.x + place.width / 2, place.y + place.height / 2};
        View::performWithoutAnimation([&] {
            overlay.root()->setAlpha(0);
            // Translate rather than scale while fading: constant pixel bounds avoid thrashing IPR's TexturePool
            sheet->setCenter({rest.x, rest.y + 10});
        });
        if (context.services.hypr) {
            updates.clear();
            updates.add(context.services.hypr->changed, [this] {
                if (!std::exchange(syncPosted, true)) {
                    later.run([this] {
                        syncPosted = false;
                        if (overlay.isOpen()) {
                            sync();
                        }
                    });
                }
            });
            context.services.hypr->update(); // where dragged windows are by now
        }
        overlay.open(output.name, kEnter, [this, rest] {
            overlay.root()->setAlpha(1);
            sheet->setCenter(rest);
        });
        notify(true);
    }

    // ---- Content ----

    void sync() {
        const auto *hypr = context.services.hypr;
        const std::vector<HyprWindow> none;
        const auto &windows = hypr ? hypr->windows() : none;
        const int focused = hypr ? hypr->focusedWorkspace() : 1;
        for (int id = 1; id <= kUserWorkspaces; ++id) {
            auto &space = spaces[size_t(id - 1)];
            const bool active = focused == id;
            const auto count = std::ranges::count(windows, id, &HyprWindow::workspaceId);
            ui::setText(*space.count, count ? "창 " + std::to_string(count) + "개" : "비어 있음");
            space.view->setResting(active ? color::accent() : color::subtle());
            space.view->setHoverColor(active ? color::accent() : color::hover());
            space.number->setTextColor(active ? color::onAccent() : count ? color::ink() : color::sheetMuted());
            space.count->setTextColor(active ? color::onAccent() : color::sheetMuted());
        }
        for (size_t index = 0; index < scopes.size(); ++index) {
            const bool on = (index == 0) == all;
            scopes[index].view->setResting(on ? color::pressed() : color::clear());
            scopes[index].label->setTextColor(on ? color::ink() : color::sheetMuted());
        }

        const auto shown = overviewWindows(windows, all, focused);
        std::vector<std::shared_ptr<Card>> next;
        std::vector<std::shared_ptr<Card>> fresh;
        const auto iconFor = [this](std::string_view windowClass, double points) -> std::shared_ptr<const Image> {
            const std::pair<std::string, int> key{std::string(windowClass), int(std::lround(points))};
            if (const auto found = iconCache.find(key); found != iconCache.end()) {
                return found->second;
            }
            auto image = ui::appPicture(context, windowClass, points);
            return iconCache.emplace(key, std::move(image)).first->second;
        };
        for (const HyprWindow *window : shown) {
            const auto found = std::ranges::find(cards, window->address, [](const auto &card) { return card->address; });
            std::shared_ptr<Card> card = found != cards.end() ? *found : makeCard();
            if (found == cards.end()) {
                fresh.push_back(card);
            }
            card->show(*window, context, iconFor);
            next.push_back(card);
        }
        // The selection moves on to what took the place of a closed window
        const auto old = std::ranges::find(cards, selected, [](const auto &card) { return card->address; });
        const size_t before = old == cards.end() ? 0 : size_t(old - cards.begin());
        for (const auto &card : cards) {
            if (std::ranges::find(next, card) == next.end()) {
                card->clearImages();
                card->removeFromSuperview();
            }
        }
        cards = std::move(next);
        if (indexOf(selected) < 0) {
            selected = cards.empty() ? "" : cards[std::min(before, cards.size() - 1)]->address;
        }
        for (const auto &card : cards) {
            card->setSelected(card->address == selected);
        }
        ui::setText(*total, "창 " + std::to_string(cards.size()) + "개");
        empty->setHidden(!cards.empty());
        layout(overlay.isOpen(), fresh);
        for (const auto &card : fresh) {
            requestPicture(card);
        }
    }

    std::shared_ptr<Card> makeCard() {
        auto card = Pressable::create<Card>();
        const std::weak_ptr<Card> weak = card;
        const auto withCard = [this, weak](auto action) {
            return [this, weak, action](Button) {
                later.run([weak, action] {
                    if (const auto kept = weak.lock()) {
                        action(*kept);
                    }
                });
            };
        };
        // Buttons are beside the card's content, which takes no input
        card->closeButton = Pressable::create(14.0);
        card->closeButton->setResting(color::floating());
        card->closeButton->setHoverColor(color::red());
        auto cross = IconView::create();
        cross->setSymbol("xmark", 11, ImageSymbolWeight::Bold);
        cross->setFrame({0, 0, 28, 28});
        card->closeButton->content()->addSubview(cross);
        card->closeButton->setAlpha(0);
        card->closeButton->onTap = withCard([this](Card &card) { closeWindow(card.address); });
        card->addSubview(card->closeButton);
        card->movePlate->setAlpha(0);
        for (int id = 1; id <= kUserWorkspaces; ++id) {
            auto button = Pressable::create(8.0);
            auto text = ui::label(std::to_string(id), 11.5, FontWeight::Semibold, color::ink());
            button->content()->addSubview(text);
            button->onTap = withCard([this, id](Card &card) { moveWindow(card.address, id); });
            card->movePlate->addSubview(button);
            card->moveButtons[size_t(id - 1)] = button;
            card->moveLabels[size_t(id - 1)] = text;
        }
        card->addSubview(card->movePlate);
        card->closeButton->onHover = [cross](bool inside) { cross->setTint(inside ? color::onAccent() : color::ink()); };
        card->onTap = [this, weak](Button button) {
            later.run([this, weak, button] {
                if (const auto kept = weak.lock()) {
                    button == Button::Middle ? closeWindow(kept->address) : focusWindow(kept->address);
                }
            });
        };
        grid->addSubview(card);
        return card;
    }

    void requestPicture(const std::shared_ptr<Card> &card) {
        auto *copy = context.services.screencopy;
        if (!copy || card->window.stableId.empty()) {
            return;
        }
        const double scale = ui::displayScale();
        const double width = std::max(1.0, fit.tileWidth - 2 * kPreviewInset);
        const double height = std::max(1.0, fit.tileHeight - kChrome - kPreviewInset);
        // Exact native-density thumbnail size, capped so 1-window captures stay lean and never request full-screen buffers
        const int maxWidth = std::clamp(int(std::lround(width * scale)), 64, 640);
        const int maxHeight = std::clamp(int(std::lround(height * scale)), 40, 400);
        copy->capture(
            os_services::CaptureTarget::ofWindow(card->window.stableId),
            later.guard([this, weak = std::weak_ptr<Card>(card), wanted = generation](os_services::ImagePtr image, const std::string &) {
                const auto kept = weak.lock();
                if (kept && image && wanted == generation) {
                    kept->setPicture(image);
                }
            }),
            maxWidth, maxHeight
        );
    }

    // ---- Layout ----

    // Beside the taskbar, which stays up meanwhile
    RectD sheetFrame(SizeD output) const {
        const auto prefs = context.services.system ? context.services.system->barPrefs() : os_services::BarPrefs{};
        const auto bar = barGeometry(parseEdge(prefs.edge), false, output).reserved;
        const double left = bar.left ? bar.left + 12 : kMargin, right = bar.right ? bar.right + 12 : kMargin;
        const double top = bar.top ? bar.top + 12 : kMargin, bottom = bar.bottom ? bar.bottom + 12 : kMargin;
        return {left, top, output.width - left - right, output.height - top - bottom};
    }

    SizeD room() const {
        const auto size = sheet->bounds().size;
        return {size.width - 2 * kInset, size.height - 2 * kInset - kStrip - 18 - kFooter};
    }

    void layout(bool animated, const std::vector<std::shared_ptr<Card>> &fresh = {}) {
        const auto surface = overlay.root()->bounds().size;
        if (surface.width > 0 && overlay.isOpen() && !animated) {
            View::performWithoutAnimation([&] {
                // Not its frame, which means nothing while it grows in
                place = sheetFrame({surface.width, surface.height});
                ui::place(*sheet, place);
            });
        }
        const auto size = sheet->bounds().size;
        View::performWithoutAnimation([&] {
            double x = kInset;
            for (const auto &space : spaces) {
                ui::place(*space.view, {x, kInset, kSpaceWidth, kStrip});
                ui::place(*space.number, {14, 0, 20, kStrip});
                ui::place(*space.count, {42, 0, kSpaceWidth - 48, kStrip});
                x += kSpaceWidth + 10;
            }
            constexpr double kScope = 84;
            const double scopeWidth = 2 * kScope + 8, scopeLeft = size.width - kInset - scopeWidth;
            ui::place(*scopePlate, {scopeLeft, kInset + (kStrip - 36) / 2, scopeWidth, 36});
            for (size_t index = 0; index < scopes.size(); ++index) {
                ui::place(*scopes[index].view, {4 + double(index) * kScope, 4, kScope, 28});
                ui::place(*scopes[index].label, {0, 0, kScope, 28});
            }
            ui::place(*total, {scopeLeft - 90, kInset, 76, kStrip});
            ui::place(*footer, {kInset, size.height - kInset - 16, size.width - 2 * kInset, 18});
        });
        const SizeD space = room();
        const double top = kInset + kStrip + 18;
        const auto next = fitGrid(cards.size(), space, kAspect, kChrome, kGap);
        fit = next;
        View::performWithoutAnimation([&] {
            ui::place(*grid, {kInset, top, space.width, space.height});
            ui::place(*empty, {kInset, top + space.height / 2 - 14, space.width, 28});
            const ipr::Size contentSize{space.width, std::max(space.height, fit.height)};
            if (grid->contentSize() != contentSize) {
                grid->setContentSize(contentSize);
            }
            grid->setScrollEnabled(fit.scrolls);
            grid->layer()->setClipToBounds(fit.scrolls);
        });
        const auto position = [&](size_t index) { ui::place(*cards[index], gridTile(fit, index, cards.size(), space, kGap)); };
        const auto isFresh = [&](const auto &card) { return std::ranges::find(fresh, card) != fresh.end(); };
        View::performWithoutAnimation([&] {
            for (size_t index = 0; index < cards.size(); ++index) {
                if (!animated || isFresh(cards[index])) {
                    position(index);
                }
            }
        });
        if (animated) {
            bool anyMoved = false;
            for (size_t index = 0; index < cards.size(); ++index) {
                if (isFresh(cards[index])) {
                    continue;
                }
                const RectD target = gridTile(fit, index, cards.size(), space, kGap);
                const auto curSize = cards[index]->bounds().size;
                const auto curCenter = cards[index]->center();
                if (curSize.width != target.width || curSize.height != target.height ||
                    curCenter.x != target.x + target.width / 2 || curCenter.y != target.y + target.height / 2) {
                    anyMoved = true;
                    break;
                }
            }
            if (anyMoved) {
                View::animateSpring(0.32, 0.1, 0, 0, {}, [&] {
                    for (size_t index = 0; index < cards.size(); ++index) {
                        if (!isFresh(cards[index])) {
                            position(index);
                        }
                    }
                });
            }
        }
    }

    // ---- Actions ----

    int indexOf(const std::string &address) const {
        const auto found = std::ranges::find(cards, address, [](const auto &card) { return card->address; });
        return found == cards.end() ? -1 : int(found - cards.begin());
    }

    void select(int index, bool reveals = true) {
        if (index < 0 || index >= int(cards.size())) {
            return;
        }
        selected = cards[size_t(index)]->address;
        for (const auto &card : cards) {
            card->setSelected(card->address == selected);
        }
        if (fit.scrolls && reveals) {
            const RectD tile = gridTile(fit, size_t(index), cards.size(), room(), kGap);
            const double offset = grid->contentOffset().y, height = room().height;
            const double next = tile.y < offset ? tile.y : tile.bottom() > offset + height ? tile.bottom() - height : offset;
            if (next != offset) {
                grid->setContentOffset({0, next}, true);
            }
        }
    }

    // The pointer selects as the keys do. Where it rests when the panel opens selects nothing, so Enter
    // still leads back to the window one came from.
    void point(PointD at) {
        if (!pointerStart) {
            pointerStart = at;
        }
        if (std::hypot(at.x - pointerStart->x, at.y - pointerStart->y) < 4) {
            return;
        }
        for (size_t index = 0; index < cards.size(); ++index) {
            const RectD frame = cardFrame(index);
            if (at.x >= frame.x && at.x < frame.right() && at.y >= frame.y && at.y < frame.bottom()) {
                if (cards[index]->address != selected) {
                    select(int(index), false);
                }
                return;
            }
        }
    }

    RectD cardFrame(size_t index) const {
        RectD tile = gridTile(fit, index, cards.size(), room(), kGap);
        tile.x += place.x + kInset;
        tile.y += place.y + kInset + kStrip + 18 - grid->contentOffset().y;
        return tile;
    }

    void finish(std::function<void()> after) {
        if (!overlay.isOpen()) {
            return;
        }
        ++generation;
        updates.clear();
        const ipr::Point rest{place.x + place.width / 2, place.y + place.height / 2};
        overlay.close(kLeave, [this, rest] {
            overlay.root()->setAlpha(0);
            sheet->setCenter({rest.x, rest.y + 8});
        }, std::move(after));
    }

    void focusWindow(const std::string &address) {
        finish([this, address] {
            if (context.services.hypr) {
                context.services.hypr->focusWindow(address);
            }
        });
    }
    void closeWindow(const std::string &address) {
        if (context.services.hypr) {
            context.services.hypr->closeWindow(address);
        }
    }
    void moveWindow(const std::string &address, int workspace) {
        const int index = indexOf(address);
        if (context.services.hypr && index >= 0 && cards[size_t(index)]->window.workspaceId != workspace) {
            context.services.hypr->moveWindowToWorkspace(address, workspace);
        }
    }
    void switchTo(int workspace) {
        finish([this, workspace] {
            if (context.services.hypr) {
                context.services.hypr->focusWorkspace(workspace);
            }
        });
    }
    void setScope(bool everything) {
        if (std::exchange(all, everything) != everything) {
            sync();
        }
    }

    void key(const wayland::KeyInput &event) {
        if (!event.pressed || !overlay.isOpen()) {
            return;
        }
        constexpr uint32_t kFirstDigit = 2; // KEY_1, whatever Shift or the input method make of it
        if (event.keycode >= kFirstDigit && event.keycode < kFirstDigit + kUserWorkspaces) {
            const int id = int(event.keycode - kFirstDigit) + 1;
            later.run([this, id, moves = (event.modifiers & wayland::ModifierShift) != 0] {
                moves ? moveWindow(selected, id) : switchTo(id);
            });
            return;
        }
        const int index = indexOf(selected);
        switch (event.keysym) {
            case XKB_KEY_Escape: later.run([this] { finish({}); }); break;
            case XKB_KEY_Left: select(std::max(0, index - 1)); break;
            case XKB_KEY_Right: select(index + 1); break;
            case XKB_KEY_Up: select(index - fit.columns); break;
            case XKB_KEY_Down:
                // From above a short last row, to its end
                select(index + fit.columns < int(cards.size())          ? index + fit.columns
                       : index / fit.columns < fit.rows - 1 ? int(cards.size()) - 1
                                                            : index);
                break;
            case XKB_KEY_Tab:
            case XKB_KEY_ISO_Left_Tab: later.run([this] { setScope(!all); }); break;
            case XKB_KEY_Return:
            case XKB_KEY_KP_Enter:
                if (index >= 0) {
                    later.run([this, address = selected] { focusWindow(address); });
                }
                break;
            case XKB_KEY_Delete:
            case XKB_KEY_BackSpace:
                if (index >= 0) {
                    closeWindow(selected);
                }
                break;
            default: break;
        }
    }
};

OverviewPanel::OverviewPanel(ShellContext &context) : impl_(std::make_unique<Impl>(*this, context)) {}
OverviewPanel::~OverviewPanel() = default;

void OverviewPanel::open(bool allWorkspaces) {
    if (!isOpen()) {
        impl_->open(allWorkspaces);
    } else if (impl_->all == allWorkspaces) {
        close();
    } else {
        impl_->setScope(allWorkspaces);
    }
}
void OverviewPanel::close() {
    impl_->finish({});
}
bool OverviewPanel::isOpen() const {
    return impl_->overlay.isOpen();
}
void OverviewPanel::setAppearance(bool lightMode) {
    impl_->overlay.setAppearance(lightMode ? UserInterfaceStyle::Light : UserInterfaceStyle::Dark);
}
void OverviewPanel::setVisible(bool visible) {
    if (visible && !isOpen()) {
        impl_->open(true);
    } else if (!visible) {
        close();
    }
}
void OverviewPanel::shutdown() {
    impl_->overlay.closeNow();
}
std::optional<RectD> OverviewPanel::cardFrame(const std::string &address) const {
    const int index = impl_->indexOf(address);
    if (index < 0) {
        return std::nullopt;
    }
    return impl_->cardFrame(size_t(index));
}
std::string OverviewPanel::selectedWindow() const {
    return impl_->selected;
}
size_t OverviewPanel::cardCount() const {
    return impl_->cards.size();
}
LinuxHost &OverviewPanel::host() const {
    return impl_->overlay.host();
}

} // namespace os_shell::bar
