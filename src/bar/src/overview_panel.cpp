// The open windows, by what is in them: one sheet of glass, their pictures and their names (Win+Tab).
#include "os_shell/bar/overview_panel.hpp"

#include "menu_popup.hpp"
#include "ui.hpp"

#include "UiUi/Controllers/ViewController.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Menus/ContextMenuInteraction/ContextMenuInteraction.h"
#include "UiUi/Views/LiquidLens/LiquidLensView.h"
#include "UiUi/Views/ScrollView/ScrollView.h"
#include "UiUi/Views/SegmentedControl/SegmentedControl.h"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace os_shell::bar {
namespace {

using namespace uiui;
using os_services::HyprWindow;
using os_services::kUserWorkspaces;

constexpr double kCardWidth = 1024, kCardHeight = 592, kCardRadius = 30, kAround = 64;
constexpr double kPad = 28, kHeader = 40, kBelowHeader = 14;
constexpr double kCaption = 28, kGutter = 20, kPicture = 10, kIcon = 16;
constexpr double kReach = 8; // of the pill beyond the window it lies under, and so of the scrolling area beyond the grid
constexpr double kPreviewMaxWidth = 620, kPreviewMaxHeight = 476;
// Each picture is made smaller on this thread, and one that is on its way cannot be called back
constexpr size_t kCapturesAtOnce = 3;
constexpr int kCaptureTries = 3;

// The text of a segment as a picture: the control's own label does not take the ink
std::shared_ptr<const Image> segmentPicture(const std::string &text, const TraitCollection &traits) {
    const auto shade = ui::color::ink().components(traits);
    const Color ink(shade.red, shade.green, shade.blue, shade.alpha);
    const auto layout = StringLayout::create(AttributedString(text, {.font = Font::systemFont(12.5, FontWeight::Medium), .foregroundColor = ink, .paragraphStyle = {}}), traits);
    const auto image = layout ? layout->image({ui::snapUp(layout->size().width), ui::snapUp(layout->size().height)}, ui::displayScale()) : nullptr;
    return image ? image->withRenderingMode(ImageRenderingMode::AlwaysOriginal) : nullptr;
}

// Tells when the ground turns from light to dark
class Sheet final : public View {
    public:
    std::function<void()> onTraits;

    protected:
    void traitCollectionDidChange(const TraitCollection &previous) override {
        View::traitCollectionDidChange(previous);
        if (onTraits) {
            onTraits();
        }
    }
};

// What a window's picture answers to besides a click: the pointer that comes to it and what asks for its menu.
class TileDelegate final : public PointerInteractionDelegate, public ContextMenuInteractionDelegate {
    public:
    std::function<void(PointD)> onPointer; // in the tile
    std::function<void(PointD)> onMenu;    // in the tile

    std::shared_ptr<PointerRegion> regionForRequest(
        PointerInteraction &, const PointerRegionRequest &request, const std::shared_ptr<PointerRegion> &region
    ) override {
        if (onPointer) {
            onPointer({request.location.x, request.location.y});
        }
        return region;
    }
    // Neither larger nor with a shadow: only the pill says that it is the one
    std::optional<PointerStyle> styleForRegion(PointerInteraction &interaction, const std::shared_ptr<PointerRegion> &) override {
        auto still = PointerHoverEffect::effectWithPreview(TargetedPreview(interaction.view()));
        still->setPreferredTintMode(PointerEffectTintMode::None);
        still->setPrefersScaledContent(false);
        still->setPrefersShadow(false);
        return PointerStyle::styleWithEffect(still);
    }
    std::shared_ptr<ContextMenuConfiguration> configurationForMenuAtLocation(ContextMenuInteraction &, ipr::Point at) override {
        // Glass on this surface would not blur the pictures below it, so the menu has one of its own
        if (onMenu) {
            onMenu({at.x, at.y});
        }
        return nullptr;
    }
};

struct Tile {
    explicit Tile(std::string id) : address(std::move(id)) {
        picture->setContentGravity(ipr::ContentGravity::Resize);
        picture->setClipsToBounds(true);
        ui::setRadius(*picture, kPicture);
        // What clips to its corners has no shadow outside of them
        ui::lift(*shade);
        shade->layer()->setShadowPathIsBounds(true);
        shade->setHidden(true);
        pill->setHidden(true);
        for (const auto &view : {emblem, icon}) {
            view->setContentGravity(ipr::ContentGravity::ResizeAspect);
        }
        for (const std::shared_ptr<View> &view : std::initializer_list<std::shared_ptr<View>>{pill, shade, picture, emblem, icon, letter, title, detail}) {
            view->setUserInteractionEnabled(false);
            button->addSubview(view);
        }
    }

    void show(const ShellContext &context, const HyprWindow &window, const os_services::HyprMonitor *monitor) {
        stableId = window.stableId;
        if (!pictured && window.width > 0 && window.height > 0) {
            ratio = double(window.height) / window.width;
        }
        name = !window.title.empty() ? window.title : !window.appClass.empty() ? window.appClass : "제목 없는 창";
        ui::setText(*title, name);
        space = workspaceBadge(window);
        state = stateBadge(window, monitor);
        if (std::exchange(appClass, window.appClass) != window.appClass || !named) {
            named = true;
            const auto app = ui::appPicture(context, appClass, 64);
            emblem->setImage(app);
            icon->setImage(app);
            ui::setText(*letter, app ? "" : monogram(appClass.empty() ? name : appClass));
        }
    }

    void setImage(std::shared_ptr<const Image> image) {
        if (!image || image == picture->image()) {
            return;
        }
        pictured = true;
        ratio = image->size().height / std::max(1., image->size().width);
        picture->setImage(std::move(image));
        layout(box);
    }

    // The picture as large as its place allows, in the middle of it
    void layout(RectD frame) {
        box = frame;
        const double width = box.width, height = std::max(1., box.height - kCaption);
        const double wide = ui::snap(std::clamp(height / ratio, 1., width)), tall = ui::snap(std::min(height, wide * ratio));
        const RectD shown{ui::snap((width - wide) / 2), height - tall, wide, tall};
        ui::place(*button, box);
        ui::place(*pill, {-kReach, -kReach, width + 2 * kReach, box.height + 2 * kReach});
        ui::place(*picture, shown);
        ui::place(*shade, shown);
        shade->setHidden(!pictured);
        const bool app = bool(icon->image());
        emblem->setHidden(pictured || !app);
        letter->setHidden(pictured || app);
        icon->setHidden(!app);
        ui::place(*emblem, {ui::snap((width - 64) / 2), ui::snap((height - 64) / 2), 64, 64});
        ui::place(*letter, {0, ui::snap((height - 32) / 2), width, 32});

        // Name and place on one line, 18 high in the 28 below the picture
        const double y = height + 9, from = app ? kIcon + 8 : 0;
        ui::place(*icon, {0, y + 1, kIcon, kIcon});
        ui::setText(*detail, state.empty() ? space : space.empty() ? state : space + " · " + state);
        const double least = std::min(120., ui::textWidth(*title)) + 12;
        if (ui::textWidth(*detail) > width - from - least && !state.empty()) {
            ui::setText(*detail, space);
        }
        if (ui::textWidth(*detail) > width - from - least) {
            ui::setText(*detail, "");
        }
        const double note = ui::textWidth(*detail);
        ui::place(*detail, {width - note, y, note, 18});
        ui::place(*title, {from, y, std::max(1., width - from - (note > 0 ? note + 12 : 0)), 18});
    }

    void choose(bool now) {
        chosen = now;
        const auto font = Font::systemFont(12.5, now ? FontWeight::Semibold : FontWeight::Medium);
        if (!(title->font() == font)) {
            title->setFont(font);
        }
        pill->setHidden(!now);
        layout(box);
    }

    std::string address, stableId, appClass, name, space, state;
    double ratio = .625; // height by width
    RectD box;           // in the scrolling area
    bool pictured = false, named = false, chosen = false;
    std::shared_ptr<Button> button = std::make_shared<Button>();
    std::shared_ptr<ImageView> picture = std::make_shared<ImageView>(), emblem = std::make_shared<ImageView>(), icon = std::make_shared<ImageView>();
    std::shared_ptr<Label> title = ui::label("", 12.5, FontWeight::Medium, ui::color::ink(), TextAlignment::Left);
    std::shared_ptr<Label> detail = ui::label("", 11.5, FontWeight::Medium, ui::color::ink(), TextAlignment::Right);
    std::shared_ptr<Label> letter = ui::label("", 24, FontWeight::Semibold, ui::color::ink());
    std::shared_ptr<View> pill = ui::pill(kPicture + kReach), shade = ui::plate(kPicture, Color::clear());
    std::shared_ptr<TileDelegate> delegate = std::make_shared<TileDelegate>();
};

} // namespace

struct OverviewPanel::Impl {
    Impl(OverviewPanel &panel, ShellContext &context)
        : owner(panel), context(context), overlay(context, "os-overview"), menu(context), later(context.app.loop()) {
        overlay.setTrimAfterEnter(true);
        overlay.setKeyHandler([this](const auto &event) { return handle(event); });
        overlay.onHidden = [this] {
            if (menu.isOpen()) {
                menu.closeNow(); // the output went, and not by way of close()
            }
            reset();
            notify(false);
        };
        const auto root = overlay.root();
        root->onBackgroundTap = [this](ui::Button, PointD at) {
            const bool inside = at.x >= card.x && at.x < card.right() && at.y >= card.y && at.y < card.bottom();
            if (!inside) {
                close();
            }
        };
        root->onLayout = [this] {
            const auto bounds = overlay.root()->bounds().size;
            const SizeD size{bounds.width, bounds.height};
            if (glass && size != outputSize && size.width > 0 && size.height > 0) {
                layout(size);
            }
        };
    }

    void notify(bool open) {
        if (std::exchange(announced, open) != open && owner.onOpenChanged) {
            owner.onOpenChanged(open);
        }
    }

    void build() {
        glass = ui::glass(kCardRadius);
        overlay.root()->addSubview(glass);
        sheet = std::make_shared<Sheet>();
        sheet->onTraits = [this] { inkSegments(); };
        ui::lay(*glass, sheet);

        scroll = std::make_shared<ScrollView>();
        scroll->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
        scroll->setBounces(false);
        scroll->setDelaysContentTouches(false);
        scroll->setShowsHorizontalScrollIndicator(false);
        scroll->topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
        sheet->addSubview(scroll);

        heading = ui::label("열린 창", 20, FontWeight::Semibold, ui::color::ink(), TextAlignment::Left);
        sheet->addSubview(heading);
        count = ui::label("", 13, FontWeight::Medium, ui::color::ink(), TextAlignment::Left);
        sheet->addSubview(count);
        scope = std::make_shared<SegmentedControl>();
        scope->setSegments({Segment{"전체", {}}, Segment{"현재", {}}});
        scope->setPointerInteractionEnabled(true);
        const auto &lens = scope->liquidLensView();
        lens->setRestingBackgroundColor(ui::color::pill());
        lens->setRestingShadow(LiquidLensRestingShadow{.color = Color::black(), .opacity = .14f, .radius = 3, .offset = {0, 1}});
        scope->setAction([this](auto) { changeScope(scope->selectedSegmentIndex() == 0); });
        sheet->addSubview(scope);
        inkSegments();

        empty = ui::label("", 14, FontWeight::Semibold, ui::color::ink());
        sheet->addSubview(empty);
    }

    void inkSegments() {
        if (scope) {
            const auto &traits = sheet->traitCollection();
            scope->setImage(segmentPicture("전체", traits), 0);
            scope->setImage(segmentPicture("현재", traits), 1);
        }
    }

    void open(bool allWorkspaces) {
        if (overlay.isOpen()) {
            if (all == allWorkspaces) {
                close();
            } else {
                changeScope(allWorkspaces);
            }
            return;
        }
        // Asked for again while it fades out, it has its pictures already
        auto pictures = std::move(captures);
        reset();
        captures = std::move(pictures);
        all = allWorkspaces;
        const auto output = ui::outputInfo(context.app, ui::focusedOutput(context));
        scale = std::max(1., output.scale);
        outputSize = ui::sizeOf(output);
        build();
        scope->setSelectedSegmentIndex(all ? 0 : 1);
        if (auto *hypr = context.services.hypr) {
            if (const auto *active = hypr->activeWindow()) {
                selected = active->address;
            }
            listeners.add(hypr->changed, [this] { refresh(); });
            hypr->update();
        }
        refresh();
        // The glass comes up in its place; only what lies in it has a way to go
        overlay.root()->setAlpha(0);
        sheet->setTransform(ipr::Transform3D::translation(0, 8));
        overlay.open(output.name, .2, [this] {
            overlay.root()->setAlpha(1);
            sheet->setTransform({});
        });
        capture(); // not before it counts as open
        notify(true);
    }

    void reset() {
        listeners.clear();
        if (glass) {
            glass->removeFromSuperview();
        }
        tiles.clear();
        captures.clear();
        queue.clear();
        failures.clear();
        if (auto *apps = context.services.apps) {
            apps->icons().trimImages();
        }
        selected.clear();
        pointer.reset();
        glass.reset();
        sheet.reset();
        scroll.reset();
        scope.reset();
        heading.reset();
        count.reset();
        empty.reset();
    }

    void close(std::function<void()> after = {}) {
        if (!overlay.isOpen()) {
            return;
        }
        listeners.clear();
        queue.clear();
        menu.close();
        overlay.close(.14, [this] { overlay.root()->setAlpha(0); }, std::move(after));
        notify(false);
    }

    void changeScope(bool showAll) {
        if (all == showAll || !overlay.isOpen()) {
            return;
        }
        all = showAll;
        const size_t index = all ? 0 : 1;
        if (scope->selectedSegmentIndex() != index) {
            scope->setSelectedSegmentIndex(index, true);
        }
        scroll->setContentOffset({});
        refresh();
        reveal(false);
    }

    // A window keeps its tile for as long as it is shown, and so its picture
    void refresh() {
        const auto *hypr = context.services.hypr;
        const int current = hypr ? hypr->focusedWorkspace() : 1;
        const auto windows = hypr ? overviewWindows(hypr->windows(), all, current) : std::vector<const HyprWindow *>{};
        const int old = selection();
        const size_t before = tiles.size();
        std::vector<Tile> next;
        for (const auto *window : windows) {
            const auto kept = std::ranges::find(tiles, window->address, &Tile::address);
            next.push_back(kept != tiles.end() ? std::move(*kept) : make(window->address));
            if (kept != tiles.end()) {
                kept->address.clear();
            }
            const auto &monitors = hypr->monitors();
            const auto monitor = std::ranges::find(monitors, window->monitor, &os_services::HyprMonitor::id);
            next.back().show(context, *window, monitor == monitors.end() ? nullptr : &*monitor);
        }
        for (const auto &gone : tiles) {
            if (gone.button && !gone.address.empty()) {
                gone.button->removeFromSuperview();
            }
        }
        tiles = std::move(next);
        const auto wanted = selected;
        if (tiles.empty()) {
            selected.clear();
        } else if (selection() < 0) {
            const auto *active = hypr->activeWindow();
            selected = active && old < 0 ? active->address : "";
            if (selection() < 0) {
                selected = tiles[size_t(std::clamp(old, 0, int(tiles.size()) - 1))].address;
            }
        }
        if (menu.isOpen() && std::ranges::find(tiles, menu.owner(), &Tile::address) == tiles.end()) {
            menu.close();
        }
        ui::setText(*count, std::to_string(tiles.size()) + "개");
        count->setHidden(tiles.empty());
        empty->setHidden(!tiles.empty());
        ui::setText(*empty, all ? "열린 창이 없어요." : "이 작업 공간에는 열린 창이 없어요.");
        for (auto &tile : tiles) {
            tile.chosen = tile.address == selected;
        }
        layout(outputSize);
        if (selected != wanted || tiles.size() != before) {
            reveal(false);
        }
        // The pictures of windows that are gone are of no more use in the other scope either
        if (hypr) {
            std::erase_if(captures, [&](const auto &entry) {
                return std::ranges::find(hypr->windows(), entry.first, &HyprWindow::stableId) == hypr->windows().end();
            });
        }
        for (auto &tile : tiles) {
            snapshot(tile);
        }
        capture();
    }

    Tile make(const std::string &address) {
        Tile tile(address);
        tile.button->setAction([this, address](auto) { pick(address); });
        const auto onScreen = [this, view = std::weak_ptr<View>(tile.button)](PointD at, const auto &then) {
            const auto button = view.lock();
            if (const auto point = button ? button->convertPointToView({at.x, at.y}, overlay.root()) : std::nullopt) {
                then(PointD{std::round(point->x), std::round(point->y)});
            }
        };
        tile.delegate->onPointer = [this, address, onScreen](PointD at) { onScreen(at, [&](PointD point) { hover(address, point); }); };
        tile.delegate->onMenu = [this, address, onScreen](PointD at) { onScreen(at, [&](PointD point) { openMenu(address, point); }); };
        tile.button->addInteraction(std::make_shared<PointerInteraction>(tile.delegate));
        tile.button->addInteraction(std::make_shared<ContextMenuInteraction>(tile.delegate));
        scroll->addSubview(tile.button);
        return tile;
    }

    // A single picture per stable Wayland toplevel, shared between scopes and discarded on hide.
    void snapshot(Tile &tile) {
        const auto &id = tile.stableId;
        if (!context.services.screencopy || id.empty()) {
            return;
        }
        if (const auto found = captures.find(id); found != captures.end()) {
            tile.setImage(found->second);
        } else if (!inFlight.contains(id) && failures[id] < kCaptureTries && std::ranges::find(queue, id) == queue.end()) {
            queue.push_back(id);
        }
    }

    // A few at a time, so that closing ends it. What is on its way then still arrives, and counts if the overview is open
    // again: asking for all of them anew each time would pile them up until the shell does nothing else.
    void capture() {
        while (overlay.isOpen() && inFlight.size() < kCapturesAtOnce && !queue.empty()) {
            const auto id = std::move(queue.front());
            queue.erase(queue.begin());
            if (std::ranges::find(tiles, id, &Tile::stableId) == tiles.end()) {
                continue;
            }
            inFlight.insert(id);
            context.services.screencopy->capture(os_services::CaptureTarget::ofWindow(id),
                later.guard([this, id](const os_services::ImagePtr &pixels, const std::string &) { captured(id, pixels); }),
                int(std::ceil(kPreviewMaxWidth * scale)), int(std::ceil(kPreviewMaxHeight * scale)));
        }
    }

    void captured(const std::string &id, const os_services::ImagePtr &pixels) {
        inFlight.erase(id);
        if (!overlay.isOpen()) {
            return;
        }
        if (auto image = ui::toImage(pixels, scale)) {
            if (const auto found = std::ranges::find(tiles, id, &Tile::stableId); found != tiles.end()) {
                found->setImage(image);
            }
            captures[id] = std::move(image);
        } else {
            ++failures[id]; // asked for again with the next news about the windows
        }
        capture();
    }

    void layout(SizeD size) {
        outputSize = size;
        const auto prefs = context.services.system ? context.services.system->barPrefs() : os_services::BarPrefs{};
        const auto taken = barGeometry(parseEdge(prefs.edge), prefs.autoHide, size).reserved;
        const double freeWidth = size.width - taken.left - taken.right, freeHeight = size.height - taken.top - taken.bottom;
        const double width = std::max(1., std::min(kCardWidth, freeWidth - kAround)), height = std::max(1., std::min(kCardHeight, freeHeight - kAround));
        const auto span = [](double from, double length) { return std::pair{ui::snap(from), ui::snap(from + length) - ui::snap(from)}; };
        const auto [x, w] = span(taken.left + (freeWidth - width) / 2, width);
        const auto [y, h] = span(taken.top + (freeHeight - height) / 2, height);
        card = {x, y, w, h};
        ui::place(*glass, card);
        ui::place(*sheet, {0, 0, w, h});

        const double title = ui::textWidth(*heading);
        ui::place(*heading, {kPad, kPad + 6, title, 28});
        // On the baseline of the heading: a label centers its line on whole pixels
        const auto baseline = [](const Label &label, double height) {
            return ui::snap((height - ui::snapUp(label.intrinsicContentSize().height)) / 2) + label.firstBaselineOffsetFromTop();
        };
        ui::place(*count, {kPad + title + 12, ui::snap(kPad + 6 + baseline(*heading, 28) - baseline(*count, 20)), ui::textWidth(*count), 20});
        constexpr double segments = 128;
        ui::place(*scope, {w - kPad - segments, kPad + 6, segments, 28});

        const double top = kPad + kHeader + kBelowHeader;
        const SizeD room{std::max(1., w - 2 * kPad), std::max(1., h - top - kPad)};
        // Places have the shape of a window that fills the screen, so none moves when a picture comes in
        fit = fitGrid(tiles.size(), room, std::clamp(freeHeight / std::max(1., freeWidth), .5, .75), kCaption, kGutter);
        // As far as the sheet reaches below, where a longer list goes on
        view = {kPad - kReach, top - kReach, room.width + 2 * kReach, room.height + kReach + (fit.scrolls ? kPad : kReach)};
        scroll->setFrame(ui::rect(view));
        for (size_t i = 0; i < tiles.size(); ++i) {
            auto box = gridTile(fit, i, tiles.size(), room, kGutter);
            box.x += kReach;
            box.y += kReach;
            tiles[i].box = box;
            tiles[i].choose(tiles[i].chosen);
        }
        scroll->setContentSize({view.width, fit.scrolls ? kReach + fit.height + kPad : view.height});
        scroll->setScrollEnabled(fit.scrolls);
        scroll->setShowsVerticalScrollIndicator(fit.scrolls);
        // Nothing passes below the header, so there is nothing to soften there
        scroll->topEdgeEffect().setHidden(!fit.scrolls);
        ui::place(*empty, {kPad, ui::snap(top + (room.height - kPad) / 2 - 12), room.width, 24});
    }

    int selection() const {
        const auto found = std::ranges::find(tiles, selected, &Tile::address);
        return found == tiles.end() ? -1 : int(found - tiles.begin());
    }

    RectD frame(const Tile &tile) const {
        return {card.x + view.x + tile.box.x, card.y + view.y + tile.box.y - scroll->contentOffset().y, tile.box.width, tile.box.height};
    }

    void reveal(bool animated) {
        const int current = selection();
        if (current >= 0 && fit.scrolls) {
            const auto &box = tiles[size_t(current)].box;
            scroll->scrollRectToVisible({box.x, box.y - kReach, box.width, box.height + 2 * kReach}, animated);
        }
    }

    void select(int index) {
        const int old = selection();
        if (index < 0 || index >= int(tiles.size()) || index == old) {
            return;
        }
        selected = tiles[size_t(index)].address;
        View::performWithoutAnimation([&] {
            if (old >= 0) {
                tiles[size_t(old)].choose(false);
            }
            tiles[size_t(index)].choose(true);
        });
    }

    void step(int index) {
        select(index);
        reveal(true);
    }

    // A picture that comes to rest below a still pointer is not one the hand went to
    void hover(const std::string &address, PointD at) {
        if (!overlay.isOpen() || !pointer || *pointer == at) {
            pointer = at;
            return;
        }
        pointer = at;
        if (const auto found = std::ranges::find(tiles, address, &Tile::address); found != tiles.end()) {
            select(int(found - tiles.begin()));
        }
    }

    void openMenu(const std::string &address, PointD at) {
        const auto *window = context.services.hypr ? context.services.hypr->window(address) : nullptr;
        const auto found = std::ranges::find(tiles, address, &Tile::address);
        if (!window || found == tiles.end() || !overlay.isOpen()) {
            return;
        }
        select(int(found - tiles.begin()));
        constexpr int kClose = kUserWorkspaces + 1;
        MenuPopup::Request request;
        request.owner = address;
        request.output = overlay.output();
        request.edge = BarEdge::Top;
        request.at = at;
        for (int id = 1; id <= kUserWorkspaces; ++id) {
            const bool here = window->workspaceId == id;
            auto &row = request.root.children.emplace_back();
            row.id = id;
            row.label = here ? "지금 공간 " + std::to_string(id) : "공간 " + std::to_string(id) + "로 이동";
            row.enabled = !here;
        }
        request.root.children.emplace_back().separator = true;
        auto &shut = request.root.children.emplace_back();
        shut.id = kClose;
        shut.label = "창 닫기";
        request.symbols[kClose] = "xmark";
        request.onPick = [this, address](int id) {
            // Also when the overview was closed right after
            if (auto *hypr = context.services.hypr) {
                id == kClose ? hypr->closeWindow(address) : hypr->moveWindowToWorkspace(address, id);
            }
        };
        menu.open(std::move(request));
    }

    void pick(std::string address) {
        if (!address.empty()) {
            close([hypr = context.services.hypr, address = std::move(address)] {
                if (hypr) {
                    hypr->focusWindow(address);
                }
            });
        }
    }

    void remove(const std::string &address) {
        if (auto *hypr = context.services.hypr; overlay.isOpen() && hypr && !address.empty()) {
            hypr->closeWindow(address);
        }
    }

    void switchWorkspace(int id) {
        close([hypr = context.services.hypr, id] {
            if (hypr) {
                hypr->focusWorkspace(id);
            }
        });
    }

    bool handle(const wayland::KeyInput &event) {
        if (!overlay.isOpen() || !event.pressed) {
            return false;
        }
        const auto key = event.keycode;
        // The keyboard only comes to the menu once that is on the screen. What is pressed until then is not meant for here.
        if (menu.isOpen()) {
            if (key == KEY_ESC) {
                menu.close();
            }
            return true;
        }
        const int current = selection();
        if (key >= KEY_1 && key < KEY_1 + kUserWorkspaces) {
            const int next = int(key - KEY_1) + 1;
            if (event.modifiers & wayland::ModifierShift) {
                if (context.services.hypr && current >= 0) {
                    context.services.hypr->moveWindowToWorkspace(selected, next);
                }
            } else {
                switchWorkspace(next);
            }
            return true;
        }
        switch (key) {
            case KEY_ESC: close(); break;
            case KEY_TAB: if (!event.repeats) changeScope(!all); break;
            case KEY_DELETE: if (!event.repeats) remove(selected); break;
            case KEY_KPENTER:
            case KEY_ENTER: pick(selected); break;
            case KEY_LEFT: step(current - 1); break;
            case KEY_RIGHT: step(current + 1); break;
            case KEY_UP: step(current - fit.columns); break;
            case KEY_DOWN:
                if (current >= 0 && current / fit.columns + 1 < fit.rows) {
                    step(std::min(current + fit.columns, int(tiles.size()) - 1));
                }
                break;
            case KEY_HOME: step(0); break;
            case KEY_END: step(int(tiles.size()) - 1); break;
            case KEY_PAGEUP:
            case KEY_PAGEDOWN: {
                const int rows = std::max(1, int((view.height + kGutter) / (fit.tileHeight + kGutter)));
                step(std::max(0, std::min(current + (key == KEY_PAGEUP ? -rows : rows) * fit.columns, int(tiles.size()) - 1)));
                break;
            }
        }
        return true;
    }

    OverviewPanel &owner;
    ShellContext &context;
    ui::Overlay overlay;
    MenuPopup menu;
    ui::Later later;
    ui::Connections listeners;
    bool announced = false, all = true;
    double scale = 1;
    SizeD outputSize;
    GridFit fit;
    RectD card, view; // on the output, and the scrolling area in the card
    std::optional<PointD> pointer;
    std::string selected;
    std::vector<Tile> tiles;
    std::map<std::string, std::shared_ptr<const Image>> captures; // by stableId, like the rest
    std::vector<std::string> queue;
    std::set<std::string> inFlight; // outlives a close: nothing takes these back
    std::map<std::string, int> failures;
    std::shared_ptr<VisualEffectView> glass;
    std::shared_ptr<Sheet> sheet;
    std::shared_ptr<Label> heading, count, empty;
    std::shared_ptr<SegmentedControl> scope;
    std::shared_ptr<ScrollView> scroll;
};

OverviewPanel::OverviewPanel(ShellContext &context) : impl_(std::make_unique<Impl>(*this, context)) {}
OverviewPanel::~OverviewPanel() { shutdown(); }
void OverviewPanel::open(bool allWorkspaces) { impl_->open(allWorkspaces); }
void OverviewPanel::close() { impl_->close(); }
bool OverviewPanel::isOpen() const { return impl_->overlay.isOpen(); }
void OverviewPanel::setAppearance(bool lightMode) {
    const auto style = lightMode ? uiui::UserInterfaceStyle::Light : uiui::UserInterfaceStyle::Dark;
    impl_->overlay.setAppearance(style);
    impl_->menu.setAppearance(style);
}
void OverviewPanel::setVisible(bool visible) {
    if (!visible) {
        close();
    } else if (!isOpen()) {
        open(true);
    }
}
void OverviewPanel::shutdown() {
    impl_->menu.closeNow();
    impl_->overlay.closeNow();
}
std::optional<RectD> OverviewPanel::cardFrame(const std::string &address) const {
    const auto found = std::ranges::find(impl_->tiles, address, &Tile::address);
    if (!isOpen() || found == impl_->tiles.end()) {
        return {};
    }
    return impl_->frame(*found);
}
std::string OverviewPanel::selectedWindow() const { return isOpen() ? impl_->selected : std::string{}; }
size_t OverviewPanel::cardCount() const { return isOpen() ? impl_->tiles.size() : 0; }
uiui::LinuxHost &OverviewPanel::host() const { return impl_->overlay.host(); }
uiui::LinuxHost *OverviewPanel::hostIfCreated() const { return impl_->overlay.hostIfCreated(); }
uint64_t OverviewPanel::retiredFrames() const { return impl_->overlay.retiredFrames(); }

} // namespace os_shell::bar
