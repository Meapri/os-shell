#include "os_shell/menus/control_center_panel.hpp"

#include "audio_outputs.hpp"
#include "kit.hpp"
#include "os_shell/compact.hpp"
#include "os_shell/glass.hpp"
#include "os_shell/ink.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include "UiUi/Application/Window.h"
#include "UiUi/Application/WindowScene.h"
#include "UiUi/Controllers/NavigationController/NavigationController.h"
#include "UiUi/Gestures/PanGestureRecognizer/PanGestureRecognizer.h"
#include "UiUi/Gestures/TapGestureRecognizer/TapGestureRecognizer.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "UiUi/Views/CollectionViewCompositionalLayout/CollectionViewCompositionalLayout.h"
#include "UiUi/Views/CollectionViewDiffableDataSource/CollectionViewDiffableDataSource.h"
#include "UiUi/Views/CollectionViewListCell/CollectionViewListCell.h"
#include "UiUi/Views/ContentConfiguration/ContentConfiguration.h"
#include "UiUi/Views/Slider/Slider.h"
#include "UiUi/Views/Switch/Switch.h"

#include <malloc.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// One sheet above the end of the bar: the battery and two buttons, what connects, light and sound, how fast the machine
// runs, and what plays. Networks, devices, notifications and sound outputs open as pages in the same sheet.
namespace os_shell {
namespace {
namespace wl = uiui::wayland;
namespace tone = menus::tone;
using namespace uiui;
using namespace std::chrono_literals;
using menus::PanelButton;
using menus::put;
using menus::SymbolView;
using std::make_shared;
using std::shared_ptr;

constexpr double kWidth = menus::kControlWidth, kPad = menus::kControlPad, kEnd = kWidth - kPad;
constexpr double kMark = kPad + 10, kName = kPad + 30; // the middle of the symbols, and where names begin
constexpr double kRow = 38, kSwitchWidth = CompactSwitch::kWidth;
constexpr double kPageTop = 52;                        // below the header of a page
constexpr double kMedia = 40;
constexpr double kIn = .16, kOut = .11, kTravel = 6;
constexpr auto kSpinnerDelay = 160ms; // work that is done sooner does not get a spinner

using Run = std::function<void()>;
enum class Page { Wifi, Bluetooth, Inbox, Audio };

// ---- What answers to the pointer and the keyboard ----

// A line across the sheet. The white pill lies behind it under the pointer, and where the keyboard is.
class Row final : public Button {
public:
    static shared_ptr<Row> create(Run action = {}) {
        auto row = make_shared<Row>();
        row->pill_ = put(*row, make_shared<View>(), {});
        row->pill_->setUserInteractionEnabled(false);
        row->pill_->setBackgroundColor(tone::fill());
        row->pill_->setHidden(true);
        menus::setCorner(*row->pill_, std::min(menus::kPanelRadius - 6., (kRow - 2.) / 2.));
        menus::lift(*row->pill_);
        row->setPointerInteractionEnabled(true);
        row->run(std::move(action));
        return row;
    }

    void run(Run action) {
        active_ = bool(action);
        setAction([run = std::move(action)](const auto &) { if (run) run(); });
        if (!active_) over_ = false;
        refresh();
    }
    void setFocused(bool focused) {
        focused_ = focused;
        refresh();
    }

    std::optional<PointerStyle> pointerInteractionStyleForRegion(PointerInteraction &, const shared_ptr<PointerRegion> &) override {
        return PointerStyle::systemPointerStyle(); // neither lifted nor enlarged
    }
    void pointerInteractionWillEnterRegion(PointerInteraction &, const shared_ptr<PointerRegion> &, PointerInteractionAnimator &) override {
        over_ = active_;
        refresh();
    }
    void pointerInteractionWillExitRegion(PointerInteraction &, const shared_ptr<PointerRegion> &, PointerInteractionAnimator &) override {
        over_ = false;
        refresh();
    }

protected:
    void layoutSubviews() override {
        Button::layoutSubviews();
        const double height = std::max(0., bounds().size.height - 2);
        pill_->setFrame({6, 1, bounds().size.width - 12, height});
        menus::setCorner(*pill_, std::min(menus::kPanelRadius - 6., height / 2));
    }

private:
    void refresh() { pill_->setHidden(!over_ && !focused_); }
    shared_ptr<View> pill_;
    bool active_ = false, over_ = false, focused_ = false;
};

shared_ptr<Switch> makeSwitch(View &parent, double height, std::function<void(bool)> changed) {
    auto view = put(parent, make_shared<CompactSwitch>(), CompactSwitch::frame(kEnd, height / 2));
    view->setOnTintColor(tone::part());
    layRail(*view, CompactSwitch::kHeight);
    view->addAction([run = std::move(changed)](const auto &sender) { run(std::static_pointer_cast<Switch>(sender)->isOn()); },
                    ControlEvent::ValueChanged);
    return view;
}

// UiUi's slider with its own lens. A press on the bare track goes there as well, which its public interface leaves
// out for a mouse, and a hand that rested before it let go does not throw the value.
class LevelSlider final : public CompactSlider {
public:
    void prepare() {
        const auto self = std::static_pointer_cast<LevelSlider>(shared_from_this());
        for (const auto &gesture : gestureRecognizers()) {
            if (auto pan = std::dynamic_pointer_cast<PanGestureRecognizer>(gesture)) {
                pan_ = pan;
                pan->addTarget(self, &LevelSlider::moved);
                break;
            }
        }
        auto tap = make_shared<TapGestureRecognizer>();
        tap->addTarget(self, &LevelSlider::jump);
        addGestureRecognizer(tap);
    }

    float settledValue() {
        const auto pan = pan_.lock();
        if (pan && pan->state() == GestureState::Ended && lastMove_ && wl::monotonicSeconds() - *lastMove_ > .16) setValue(held_);
        return value();
    }

private:
    void moved(PanGestureRecognizer &pan) {
        if (pan.state() == GestureState::Began || pan.state() == GestureState::Changed) {
            held_ = value();
            lastMove_ = wl::monotonicSeconds();
        } else {
            lastMove_.reset();
        }
    }

    void jump(TapGestureRecognizer &tap) {
        const auto at = tap.locationInView(shared_from_this());
        const auto rail = trackRectForBounds(bounds());
        if (!at || isTracking() || !isEnabled() || rail.size.width <= 0) return;
        // The middle of the thumb goes there, and it stops half its width before either end
        const double thumb = thumbRectForBounds(bounds(), rail, value()).size.width;
        const double along = std::clamp((at->x - rail.origin.x - thumb / 2) / std::max(1., rail.size.width - thumb), 0., 1.);
        setValue(float(minimumValue() + along * (maximumValue() - minimumValue())), true);
        sendActionsForControlEvents(ControlEvent::ValueChanged);
    }

    std::weak_ptr<PanGestureRecognizer> pan_;
    std::optional<double> lastMove_;
    float held_ = 0;
};

// ---- The lists ----

struct Entry {
    enum class Kind { Row, Toggle, Message, Notice };
    Kind kind = Kind::Row;
    std::string id, title, detail, value, symbol;
    shared_ptr<const Image> picture;
    bool active = false, busy = false, on = false;
    Run choose, remove;
    std::function<void(bool)> change;
};

// What one line of a list shows. The list cell keeps its own sizing, swiping and reuse.
class EntryConfiguration final : public ContentConfiguration {
public:
    explicit EntryConfiguration(Entry entry) : entry(std::move(entry)) {}
    shared_ptr<View> makeContentView() const override;
    shared_ptr<const ContentConfiguration> updated(const CellConfigurationState &) const override {
        return make_shared<EntryConfiguration>(*this);
    }
    Entry entry;
};

class EntryView final : public View, public ContentView {
public:
    void build() {
        line_ = put(*this, Row::create(), {0, 0, kWidth, kRow});
        mark_ = put(*line_, SymbolView::create(), {});
        picture_ = put(*line_, make_shared<ImageView>(), {});
        picture_->setContentGravity(ipr::ContentGravity::ResizeAspect);
        picture_->setUserInteractionEnabled(false);
        for (const auto &label : {above_, title_, detail_, value_}) line_->addSubview(label);
        title_->setNumberOfLines(2);
        detail_->setNumberOfLines(0);
        check_ = put(*line_, SymbolView::create("checkmark", 13, ImageSymbolWeight::Semibold), {});
        spinner_ = put(*line_, make_shared<ActivityIndicatorView>(), {});
        spinner_->setHidesWhenStopped(true);
        spinner_->setColor(tone::ink());
        spinner_->stopAnimating();
    }

    shared_ptr<const ContentConfiguration> configuration() const override { return configuration_; }
    bool supportsConfiguration(const ContentConfiguration &other) const override {
        return dynamic_cast<const EntryConfiguration *>(&other) != nullptr;
    }

    void setConfiguration(shared_ptr<const ContentConfiguration> next) override {
        configuration_ = std::dynamic_pointer_cast<const EntryConfiguration>(next);
        if (!configuration_) return;
        const Entry &entry = configuration_->entry;
        const bool notice = entry.kind == Entry::Kind::Notice;
        line_->run(entry.choose);
        mark_->show(entry.symbol);
        mark_->setHidden(entry.symbol.empty() || entry.picture);
        picture_->setImage(entry.picture);
        picture_->setHidden(!entry.picture);
        above_->setText(notice ? entry.value : "");
        title_->setFont(Font::systemFont(12.5, notice || entry.active || entry.change ? FontWeight::Semibold : FontWeight::Medium));
        title_->setText(entry.title);
        detail_->setFont(Font::systemFont(notice ? 12 : 11, FontWeight::Medium));
        detail_->setText(entry.detail);
        value_->setText(notice || entry.busy || entry.active ? "" : entry.value);
        check_->setHidden(!entry.active || entry.busy || notice);
        if (entry.busy != spinner_->isAnimating()) entry.busy ? spinner_->startAnimating() : spinner_->stopAnimating();
        if (entry.change && !toggle_) {
            toggle_ = makeSwitch(*line_, kRow, [this](bool on) {
                if (configuration_ && configuration_->entry.change) configuration_->entry.change(on);
            });
        }
        if (toggle_) {
            toggle_->setHidden(!entry.change);
            if (toggle_->isOn() != entry.on) toggle_->setOn(entry.on, window() != nullptr);
        }
        if (entry.remove && !remove_)
            remove_ = put(*line_, PanelButton::round("xmark", 24, 10, {}, PanelButton::Look::Plain), {});
        if (remove_) {
            remove_->setHidden(!entry.remove);
            remove_->setAction(entry.remove);
        }
        setNeedsLayout();
    }

    void setFocused(bool focused) { line_->setFocused(focused); }

    ipr::Size sizeThatFits(ipr::Size size) const override { return {size.width, arrange(false)}; }

protected:
    void layoutSubviews() override {
        View::layoutSubviews();
        arrange(true);
    }

private:
    double arrange(bool apply) const {
        if (!configuration_) return kRow;
        const Entry &entry = configuration_->entry;
        const bool notice = entry.kind == Entry::Kind::Notice;
        const double x = entry.symbol.empty() && !entry.picture ? kPad : kName;
        const double end = notice ? kEnd - 30 : entry.change ? kEnd - kSwitchWidth - 10 : entry.active || entry.busy ? kEnd - 26
                           : entry.value.empty() ? kEnd : kEnd - 46;
        const auto heightOf = [](const Label &label, double width) {
            return label.text().empty() ? 0 : std::ceil(label.sizeThatFits({width, 1000}).height);
        };
        const double above = heightOf(*above_, end - x), title = heightOf(*title_, end - x),
                     detail = heightOf(*detail_, (notice ? kEnd : end) - x);
        const double gaps = (above > 0 ? 2 : 0) + (detail > 0 ? 1 : 0), text = above + title + detail + gaps;
        const double height = std::max(kRow, text + (notice ? 16 : 8));
        if (!apply) return height;
        double y = std::floor((height - text) / 2);
        const double middle = notice ? y + above + 2 : height / 2;
        line_->setFrame({0, 0, kWidth, height});
        above_->setFrame({x, y, end - x, above});
        y += above + (above > 0 ? 2 : 0);
        title_->setFrame({x, y, end - x, title});
        y += title + (detail > 0 ? 1 : 0);
        detail_->setFrame({x, y, (notice ? kEnd : end) - x, detail});
        mark_->setFrame({kMark - 10, middle - 10, 20, 20});
        picture_->setFrame({kMark - 10, middle - 10, 20, 20});
        value_->setFrame({kEnd - 42, 0, 42, height});
        check_->setFrame({kEnd - 20, height / 2 - 10, 20, 20});
        spinner_->setFrame({kEnd - 20, height / 2 - 10, 20, 20});
        if (toggle_) toggle_->setFrame(CompactSwitch::frame(kEnd, height / 2));
        if (remove_) remove_->setFrame({kEnd - 21, 4, 24, 24});
        return height;
    }

    shared_ptr<const EntryConfiguration> configuration_;
    shared_ptr<Row> line_;
    shared_ptr<PanelButton> remove_;
    shared_ptr<SymbolView> mark_, check_;
    shared_ptr<ImageView> picture_;
    shared_ptr<Label> above_ = menus::makeLabel(11, FontWeight::Medium, tone::sub()), title_ = menus::makeLabel(12.5, FontWeight::Medium),
                      detail_ = menus::makeLabel(11, FontWeight::Medium, tone::sub()),
                      value_ = menus::makeLabel(11, FontWeight::Medium, tone::sub(), TextAlignment::Right);
    shared_ptr<ActivityIndicatorView> spinner_;
    shared_ptr<Switch> toggle_;
};

shared_ptr<View> EntryConfiguration::makeContentView() const {
    auto view = make_shared<EntryView>();
    view->build();
    view->setConfiguration(make_shared<EntryConfiguration>(*this));
    return view;
}

// A list in the place of the first page. Its lines carry the identifiers of the services.
struct Detail {
    using Source = CollectionViewDiffableDataSource<int, std::string>;
    explicit Detail(Page kind) : page(kind) {}

    void build(const shared_ptr<Detail> &self, const std::string &name, Run back) {
        auto &root = *controller->view();
        put(root, PanelButton::round("chevron.backward", 28, 12, std::move(back)), {kPad, kPad, 28, 28});
        auto title = put(root, menus::makeLabel(14, FontWeight::Semibold), {kPad + 38, kPad + 4, 150, 20});
        title->setText(name);

        const std::weak_ptr<Detail> weak = self;
        CollectionLayoutListConfiguration layout(CollectionLayoutListAppearance::Plain);
        layout.showsSeparators = false;
        layout.backgroundColor = Color::clear();
        list = put(root, make_shared<CollectionView>(CollectionViewCompositionalLayout::list(layout)),
                   {0, kPageTop, kWidth, root.bounds().size.height - kPageTop});
        list->setBackgroundColor(Color::clear());
        list->setAllowsSelection(false);
        list->setDelaysContentTouches(false);
        list->setAlwaysBounceVertical(false);
        list->setShowsHorizontalScrollIndicator(false);
        list->setContentInset({0, 0, 12, 0});
        list->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
        list->topEdgeEffect().setHidden(true);
        CollectionView::CellRegistration<CollectionViewListCell, std::string> cells(
            [weak](CollectionViewListCell &cell, const IndexPath &path, const std::string &id) {
                const auto detail = weak.lock();
                if (!detail || !detail->entries.contains(id)) return;
                cell.setBackgroundConfiguration(BackgroundConfiguration::clear());
                cell.setContentConfiguration(make_shared<EntryConfiguration>(detail->entries.at(id)));
                if (auto view = std::dynamic_pointer_cast<EntryView>(cell.contentView())) view->setFocused(detail->focus == int(path.item));
            });
        source = Source::make(list, [cells](CollectionView &view, const IndexPath &path, const std::string &id) -> shared_ptr<CollectionViewCell> {
            return view.dequeueConfiguredReusableCell(cells, path, id);
        });

        spinner = put(root, make_shared<ActivityIndicatorView>(), {kEnd - 24, kPad + 4, 20, 20});
        spinner->setHidesWhenStopped(true);
        spinner->setColor(tone::ink());
        spinner->stopAnimating();
    }

    void resize(double height) {
        controller->view()->setFrame({0, 0, kWidth, height});
        list->setFrame({0, kPageTop, kWidth, height - kPageTop});
    }

    const Entry *at(size_t index) const { return index < order.size() ? &entries.at(order[index]) : nullptr; }

    void show(std::vector<Entry> items) {
        std::vector<std::string> next;
        entries.clear();
        for (auto &item : items) {
            next.push_back(item.id);
            entries.insert_or_assign(item.id, std::move(item));
        }
        const bool same = next == order, first = order.empty();
        order = std::move(next);
        focus = std::min(focus, int(order.size()) - 1);
        typename Source::Snapshot snapshot;
        snapshot.appendSections({0});
        snapshot.appendItems(order, 0);
        if (same) snapshot.reconfigureItems(order);
        source->apply(snapshot, false);
        // What stayed in its place may say something else now
        if (!same && !first) {
            auto again = source->snapshot();
            again.reconfigureItems(order);
            source->apply(again, false);
        }
    }

    void setBusy(bool value) {
        if (value == spinner->isAnimating()) return;
        value ? spinner->startAnimating() : spinner->stopAnimating();
        if (refresh) refresh->setHidden(value);
    }

    void moveFocus(int next) {
        if (order.empty()) return;
        next = std::clamp(next, 0, int(order.size()) - 1);
        for (const int index : {focus, next}) {
            const auto cell = index >= 0 ? list->cellForItemAtIndexPath(IndexPath(size_t(index), 0)) : nullptr;
            if (auto view = cell ? std::dynamic_pointer_cast<EntryView>(cell->contentView()) : nullptr) view->setFocused(index == next);
        }
        focus = next;
        if (const auto attributes = list->layoutAttributesForItemAtIndexPath(IndexPath(size_t(next), 0)))
            list->scrollRectToVisible(attributes->frame(), false);
    }

    const Page page;
    shared_ptr<ViewController> controller = make_shared<ViewController>();
    shared_ptr<CollectionView> list;
    shared_ptr<Source> source;
    shared_ptr<ActivityIndicatorView> spinner;
    shared_ptr<PanelButton> refresh, clear;
    std::map<std::string, Entry> entries;
    std::vector<std::string> order;
    std::vector<menus::DetailRow> rows;
    std::string failure, needsPassword, connecting;
    int focus = -1;
    unsigned request = 0;
    bool busy = false;
};

shared_ptr<const Image> imageOf(const os_services::ImagePtr &pixels, double scale) {
    return pixels && !pixels->empty() ? menus::imageFromRgba(*pixels, scale) : nullptr;
}

// A line of the first page and what the keyboard does on it
struct Line {
    shared_ptr<Row> view;
    bool shown = true;
    Run enter, space;
    std::function<void(int)> adjust;
};
// The first three are menus::ConnectionIndex
enum LineIndex { WifiLine, BluetoothLine, QuietLine, BrightnessLine, VolumeLine, ProfileLine, MediaLine, kLines };

struct ConnectionLine {
    shared_ptr<SymbolView> mark;
    shared_ptr<Label> title, detail;
    shared_ptr<Switch> toggle;
};
} // namespace

struct ControlCenterPanel::Impl {
    explicit Impl(ShellContext &context) : context_(context) {}

    ~Impl() {
        connections_.clear();
        endPage();
        lifetime_.reset();
        busyTimer_.reset();
        goneTimer_.reset();
        clock_.reset();
        surface_.reset();
    }

    os_services::SystemControlService *system() const { return context_.services.system; }
    os_services::NotificationService *notifications() const { return context_.services.notifications; }
    os_services::MprisService *media() const { return context_.services.mpris; }
    os_services::IconResolver &iconResolver() {
        if (auto *apps = context_.services.apps) return apps->icons();
        if (!fallbackIcons_) fallbackIcons_ = std::make_unique<os_services::IconResolver>();
        return *fallbackIcons_;
    }
    bool visible() const { return surface_ && surface_->isPresented() && !leaving_; }

    // The surface has the room of the tallest sheet; the sheet itself lies at the end where the bar is
    wl::LayerConfig placement() const {
        const auto prefs = system() ? system()->barPrefs() : os_services::BarPrefs{};
        const double height = std::min(menus::controlLayout({}).height, menus::roomBesideBar(context_));
        return menus::besideBar(wl::panels::controlCenter({int32_t(kWidth), int32_t(height)}), prefs, menus::BarEnd::End);
    }

    // ---- The surface ----

    void makeSurface() {
        surface_ = std::make_unique<menus::PanelSurface>(context_, placement(), [this](View &content) {
            glass_ = menus::makeGlass();
            content.addSubview(glass_.sheet);
        }, std::nullopt);
        busyTimer_ = std::make_unique<wl::Timer>(context_.app.loop(), [this] { showBusy(); });
        goneTimer_ = std::make_unique<wl::Timer>(context_.app.loop(), [this] { gone(); });
        clock_ = std::make_unique<wl::Timer>(context_.app.loop(), [this] { readPosition(); });
        auto &host = surface_->host();
        host.setGlassProfile(glass_.sheet, kGlassProfile);
        host.setAdaptiveAppearance(true);
        // The controls want real hovers, and the pointer on the screen is the compositor's
        host.windowScene()->setPlatformPointerHovers(true);
        host.windowScene()->setDrawsPointer(false);
        host.windowScene()->setPointerLocked(false);
        if (appearance_) surface_->setAppearance(*appearance_);
        host.setKeyHandler([this](const wl::KeyInput &key) { return keyPressed(key); });
        surface_->onClosed = [this] {
            leaving_ = false;
            clock_->stop();
            endPage();
        };
        surface_->onHidden = [this] {
            resetNavigation();
            if (auto *apps = context_.services.apps) apps->icons().trimImages();
            else fallbackIcons_.reset();
        };
        surface_->onIdle = [this] { teardown(); };

        // Pages that slide past end at the sheet's own corners
        body_ = put(*glass_.body, make_shared<View>(), {});
        menus::setCorner(*body_, menus::kPanelRadius);
        body_->setClipsToBounds(true);
        home_ = make_shared<ViewController>();
        nav_ = make_shared<NavigationController>();
        auto root = host.contentWindow()->rootViewController();
        root->addChild(nav_);
        nav_->setNavigationBarHidden(true); // every page has its header on the sheet itself
        buildHome();
        nav_->setViewControllers({home_});
        body_->addSubview(nav_->view());
        nav_->didMoveToParent(root);
        observe();
    }

    void open() {
        if (visible()) return;
        if (!surface_) makeSurface();
        goneTimer_->stop();
        surface_->setConfig(placement());
        resetNavigation();
        setFocus(-1);
        errors_ = {};
        if (system()) system()->refresh();
        updateConnections();
        updateLevels();
        updatePower();
        updateMedia();
        layoutHome();
        for (const auto &button : {settings_, session_, mute_, outputsButton_, theme_, previous_, play_, next_}) button->settle();
        scroll_->setContentOffset({});
        const bool turning = std::exchange(leaving_, false);
        if (!turning) View::performWithoutAnimation([this] { stand(false); });
        surface_->present();
        readPosition();
        animate(kIn, true);
    }

    void close() {
        if (!visible()) return;
        endPage();
        clock_->stop();
        leaving_ = true;
        // The keyboard and the pointer are free at once
        auto config = surface_->config();
        config.keyboard = wl::KeyboardInteractivity::None;
        surface_->host().surface().setLayerConfig(config);
        surface_->host().surface().setInputRegion(std::vector<wl::Rect>{});
        goneTimer_->start(400ms); // a sleeping screen sends no frames to end the fade
        animate(kOut, false);
    }

    void stand(bool there) {
        const bool below = surface_->config().anchors & wl::AnchorBottom;
        glass_.sheet->setAlpha(there ? 1 : 0);
        body_->setTransform(there ? ipr::Transform3D::identity : ipr::Transform3D::translation(0, below ? kTravel : -kTravel));
    }

    void animate(double seconds, bool there) {
        const unsigned turn = ++turn_;
        View::animate(seconds, 0, AnimationOptions(AnimationCurve::EaseOut, 1, false, false, false, true), [this, there] { stand(there); },
                      [this, there, turn, life = std::weak_ptr(lifetime_)](bool) {
                          if (life.expired() || there || turn != turn_ || !goneTimer_) return;
                          goneTimer_->start(1ns); // not while a frame is being made
                      });
    }

    void teardown() {
        if (!surface_ || visible() || leaving_) return;
        auto oldSurface = std::move(surface_);
        retiredFrames_ += oldSurface->host().surface().stats().presents;
        connections_.clear();
        endPage();
        if (busyTimer_) busyTimer_->stop();
        busyTimer_.reset();
        if (goneTimer_) goneTimer_->stop();
        goneTimer_.reset();
        if (clock_) clock_->stop();
        clock_.reset();
        outputs_.reset();
        detail_.reset();
        nav_.reset();
        home_.reset();
        scroll_.reset();
        body_.reset();
        glass_ = {};
        lines_ = {};
        links_ = {};
        sliders_ = {};
        percent_.reset();
        time_.reset();
        song_.reset();
        artist_.reset();
        settings_.reset();
        session_.reset();
        theme_.reset();
        mute_.reset();
        outputsButton_.reset();
        previous_.reset();
        play_.reset();
        next_.reset();
        charge_.reset();
        position_.reset();
        segments_.reset();
        note_.reset();
        cover_.reset();
        profiles_.clear();
        artUrl_.clear();
        focus_ = -1;
        moving_ = false;
        pendingBack_ = false;
        oldSurface.reset();
        ::malloc_trim(0);
    }

    void gone() {
        if (!leaving_) return;
        leaving_ = false;
        surface_->hideNow();
    }

    void observe() {
        if (auto *s = system()) {
            const auto levels = [this] { if (visible()) updateLevels(); };
            const auto power = [this] { if (visible()) updatePower(); };
            connections_.on(s->brightnessChanged, levels);
            connections_.on(s->audioChanged, levels);
            connections_.on(s->batteryChanged, power);
            connections_.on(s->powerProfileChanged, power);
            connections_.on(s->networkChanged, [this] {
                if (!visible()) return;
                errors_[WifiLine].clear();
                const bool before = std::exchange(networkOn_, system()->network().wifiEnabled);
                updateConnections();
                if (on(Page::Wifi) && (before != networkOn_ || !detail_->busy)) reload(false);
            });
            connections_.on(s->bluetoothChanged, [this] {
                if (!visible()) return;
                errors_[BluetoothLine].clear();
                updateConnections();
                if (on(Page::Bluetooth) && !detail_->busy) reload(false);
            });
            connections_.on(s->failed, [this](const std::string &reason) {
                if (!visible()) return;
                const bool wifi = reason.find("radio wifi") != std::string::npos;
                if (!wifi && !reason.starts_with("bluetoothctl power")) return;
                errors_[wifi ? WifiLine : BluetoothLine] = "바꾸지 못했어요";
                updateConnections();
            });
        }
        if (media()) connections_.on(media()->changed, [this] { if (visible()) updateMedia(); });
        if (notifications()) connections_.on(notifications()->changed, [this] {
            if (!visible()) return;
            updateConnections();
            if (on(Page::Inbox)) showNotices();
        });
    }

    void settings() {
        close();
        if (context_.actions.openSettings) context_.actions.openSettings();
    }

    void session() {
        close();
        if (context_.actions.togglePanel) context_.actions.togglePanel(PanelId::SessionMenu);
    }

    // ---- The first page ----

    Row &addLine(LineIndex index, double height, Run enter = {}) {
        auto &line = lines_[index];
        line.enter = enter;
        line.view = put(*scroll_, Row::create(std::move(enter)), {0, 0, kWidth, height});
        return *line.view;
    }

    void buildHome() {
        scroll_ = put(*home_->view(), make_shared<ScrollView>(), {});
        scroll_->setShowsHorizontalScrollIndicator(false);
        scroll_->setAlwaysBounceVertical(false);
        scroll_->setDelaysContentTouches(false);
        scroll_->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
        scroll_->topEdgeEffect().setHidden(true);

        percent_ = put(*scroll_, menus::makeLabel(22, FontWeight::Semibold), {});
        time_ = put(*scroll_, menus::makeLabel(12, FontWeight::Medium), {});
        settings_ = put(*scroll_, PanelButton::round("gearshape.fill", 28, 13, [this] { settings(); }), {});
        session_ = put(*scroll_, PanelButton::round("power", 28, 13, [this] { session(); }), {});
        charge_ = put(*scroll_, menus::makeProgress(), {});

        for (const auto &[index, page] : {std::pair(WifiLine, Page::Wifi), std::pair(BluetoothLine, Page::Bluetooth), std::pair(QuietLine, Page::Inbox)}) {
            auto &row = addLine(index, kRow, [this, page] { show(page); });
            auto &view = links_[index];
            view.mark = put(row, SymbolView::create(), {kMark - 10, kRow / 2 - 10, 20, 20});
            view.title = put(row, menus::makeLabel(12.5, FontWeight::Semibold), {kName, 3, 200, 17});
            view.detail = put(row, menus::makeLabel(11, FontWeight::Medium, tone::sub()), {kName, 20, 200, 15});
            view.toggle = makeSwitch(row, kRow, [this, page](bool enabled) { setService(page, enabled); });
            lines_[index].space = [this, index, page] { if (links_[index].toggle->isEnabled()) setService(page, !links_[index].toggle->isOn()); };
        }

        // A sign at either end of a slider. Those that do something are buttons.
        const auto level = [this](LineIndex index, float least, std::function<void(double)> change) -> Row & {
            auto &row = addLine(index, 32);
            auto &slider = sliders_[index - BrightnessLine];
            slider = put(row, make_shared<LevelSlider>(), {kPad + 26, 0, kEnd - kPad - 52, 32});
            slider->setMinimumValue(least);
            slider->setMinimumTrackTintColor(tone::part());
            slider->setMaximumTrackTintColor(rail(Color::withWhite(0, .1f)));
            slider->prepare();
            slider->addAction([change](const auto &sender) { change(std::static_pointer_cast<LevelSlider>(sender)->settledValue()); },
                              ControlEvent::ValueChanged);
            lines_[index].adjust = [this, index, least, change](int step) {
                const double now = index == BrightnessLine ? system()->brightness().value : system()->audio().volume;
                change(std::clamp(now + step * .05, double(least), 1.));
            };
            return row;
        };
        const auto sign = [](View &row, std::string_view name, double middle, Run action) {
            return put(row, PanelButton::round(name, 28, 14, std::move(action), PanelButton::Look::Plain), {middle - 14, 2, 28, 28});
        };
        auto &light = level(BrightnessLine, .05f, [this](double value) { if (system()) system()->setBrightness(value); });
        put(light, SymbolView::create("sun.min.fill", 14, ImageSymbolWeight::Semibold), {kPad - 2, 6, 20, 20});
        const auto turn = [this] { if (system()) system()->setLightMode(!context_.isLight()); };
        theme_ = sign(light, "sun.max.fill", kEnd - 8, turn);
        lines_[BrightnessLine].space = turn;
        auto &sound = level(VolumeLine, 0, [this](double value) { if (system()) system()->setVolume(value); });
        const auto mute = [this] { if (system()) system()->toggleMute(); };
        mute_ = sign(sound, "speaker.fill", kPad + 8, mute);
        outputsButton_ = sign(sound, "speaker.wave.3.fill", kEnd - 8, [this] { show(Page::Audio); });
        lines_[VolumeLine].space = mute;
        lines_[VolumeLine].enter = [this] { show(Page::Audio); };

        auto &speed = addLine(ProfileLine, 40);
        segments_ = put(speed, menus::PanelSegments::create(), {kPad, 6, kEnd - kPad, 28});
        segments_->addAction([this](const auto &) {
            if (const auto selected = segments_->selectedSegmentIndex(); selected) setProfile(*selected);
        }, ControlEvent::ValueChanged);
        lines_[ProfileLine].adjust = [this](int step) {
            const auto selected = segments_->selectedSegmentIndex();
            if (selected) setProfile(size_t(std::clamp(int(*selected) + step, 0, int(profiles_.size()) - 1)));
        };

        auto &player = addLine(MediaLine, kMedia + 8);
        note_ = put(player, make_shared<View>(), {kPad, 4, kMedia, kMedia});
        note_->setBackgroundColor(tone::fill());
        note_->setUserInteractionEnabled(false);
        menus::setCorner(*note_, menus::kPanelRadius - kPad);
        put(*note_, SymbolView::create("music.note", 17), note_->bounds());
        cover_ = put(player, make_shared<ImageView>(), {kPad, 4, kMedia, kMedia});
        cover_->setUserInteractionEnabled(false);
        cover_->setClipsToBounds(true);
        menus::setCorner(*cover_, menus::kPanelRadius - kPad);
        cover_->setContentGravity(ipr::ContentGravity::ResizeAspectFill);
        song_ = put(player, menus::makeLabel(12.5, FontWeight::Semibold), {kPad + 50, 7, 142, 17});
        artist_ = put(player, menus::makeLabel(11, FontWeight::Medium, tone::sub()), {kPad + 50, 25, 142, 15});
        const auto button = [&](const char *name, double x, Run action) {
            return put(player, PanelButton::round(name, 30, 15, std::move(action), PanelButton::Look::Plain), {x, 9, 30, 30});
        };
        previous_ = button("backward.fill", kEnd - 86, [this] { if (media()) media()->previous(); });
        play_ = button("play.fill", kEnd - 56, [this] { if (media()) media()->playPause(); });
        next_ = button("forward.fill", kEnd - 26, [this] { if (media()) media()->next(); });
        lines_[MediaLine].space = [this] { if (media()) media()->playPause(); };
        position_ = put(*scroll_, menus::makeProgress(), {});
    }

    void setProfile(size_t index) {
        if (system() && index < profiles_.size()) system()->setPowerProfile(profiles_[index].id);
    }

    // Lines the machine has nothing to say on give their room back, and the sheet is as tall as what is left
    void layoutHome() {
        const auto at = menus::controlLayout({
            .battery = battery_, .notices = lines_[QuietLine].shown, .brightness = lines_[BrightnessLine].shown,
            .volume = lines_[VolumeLine].shown, .profiles = lines_[ProfileLine].shown, .media = lines_[MediaLine].shown});
        const double room = surface_->config().size.height, height = std::min(at.height, room);
        View::performWithoutAnimation([&] {
            const double top = surface_->config().anchors & wl::AnchorBottom ? room - height : 0;
            glass_.setFrame({0, top, kWidth, height});
            surface_->setInputRegion(std::vector<wl::Rect>{{0, top, kWidth, height}});
            body_->setBounds({0, 0, kWidth, height});
            body_->setCenter({kWidth / 2, height / 2});
            nav_->view()->setFrame({0, 0, kWidth, height});
            if (detail_) detail_->resize(height);
            scroll_->setFrame({0, 0, kWidth, height});
            scroll_->setContentSize({kWidth, at.height});
            const double number = menus::textWidth(*percent_);
            percent_->setFrame({kPad, at.header - 1, number, 28});
            time_->setFrame({kPad + number + 8, at.header + 5, kEnd - 72 - kPad - number - 8, 18});
            settings_->setFrame({kEnd - 64, at.header, 28, 28});
            session_->setFrame({kEnd - 28, at.header, 28, 28});
            charge_->setHidden(!battery_);
            charge_->setFrame({kPad, at.charge, kEnd - kPad, 6});
            const double tops[] = {at.wifi, at.bluetooth, at.quiet, at.brightness, at.volume, at.profiles - 6, at.media - 4};
            for (size_t i = 0; i < kLines; ++i) {
                lines_[i].view->setHidden(!lines_[i].shown);
                lines_[i].view->setFrame({0, tops[i], kWidth, lines_[i].view->bounds().size.height});
            }
            position_->setHidden(!lines_[MediaLine].shown);
            position_->setFrame({kPad, at.position, kEnd - kPad, 6});
        });
    }

    void setShown(LineIndex index, bool shown) {
        if (std::exchange(lines_[index].shown, shown) != shown && visible()) layoutHome();
    }

    void updateConnections() {
        const auto network = system() ? system()->network() : os_services::NetworkState{};
        const auto bluetooth = system() ? system()->bluetooth() : os_services::BluetoothState{};
        const auto *service = notifications();
        networkOn_ = network.wifiEnabled;
        const auto states = menus::connections(network, bluetooth, service && service->dnd(), service ? service->history().size() : 0);
        for (size_t i = 0; i < states.size(); ++i) {
            const auto &state = states[i];
            auto &view = links_[i];
            view.mark->show(state.symbol);
            view.title->setText(state.title);
            view.detail->setText(errors_[i].empty() ? state.status : errors_[i]);
            view.toggle->setHidden(!state.available);
            view.toggle->setEnabled(state.available);
            if (view.toggle->isOn() != state.on) view.toggle->setOn(state.on, visible());
        }
        setShown(QuietLine, service);
    }

    void setService(Page page, bool enabled) {
        if (page == Page::Wifi && system()) {
            errors_[WifiLine].clear();
            system()->setWifiEnabled(enabled);
        } else if (page == Page::Bluetooth && system()) {
            errors_[BluetoothLine].clear();
            system()->setBluetoothEnabled(enabled);
        } else if (page == Page::Inbox && notifications()) {
            notifications()->setDnd(enabled);
        }
    }

    void updateLevels() {
        const auto audio = system() ? system()->audio() : os_services::AudioState{};
        const auto light = system() ? system()->brightness() : os_services::BrightnessState{};
        const auto show = [](LevelSlider &slider, double value) {
            if (slider.isTracking()) return; // the hand knows better than the last report
            if (std::abs(slider.value() - float(value)) > .0005f) slider.setValue(float(value));
        };
        show(*sliders_[0], light.value);
        show(*sliders_[1], std::min(audio.volume, 1.));
        mute_->setSymbol(menus::volumeSymbol(audio.volume, audio.muted));
        setShown(BrightnessLine, light.available);
        setShown(VolumeLine, audio.available);
    }

    void updatePower() {
        const auto battery = system() ? system()->battery() : os_services::BatteryState{};
        const auto profile = system() ? system()->powerProfile() : os_services::PowerProfileState{};
        percent_->setText(battery.available ? std::to_string(battery.percent) + "%" : "전원");
        time_->setText(menus::batteryTime(battery));
        charge_->setProgress(float(battery.percent) / 100);
        battery_ = battery.available;
        auto next = menus::powerProfiles(profile);
        if (next != profiles_) {
            profiles_ = std::move(next);
            std::vector<Segment> segments;
            for (const auto &choice : profiles_) segments.push_back({choice.title, nullptr});
            segments_->setSegments(std::move(segments));
        }
        const auto active = std::ranges::find(profiles_, profile.active, &menus::PowerProfile::id);
        const auto selected = active == profiles_.end() ? std::nullopt : std::optional(size_t(active - profiles_.begin()));
        if (segments_->selectedSegmentIndex() != selected) segments_->setSelectedSegmentIndex(selected, visible());
        lines_[ProfileLine].shown = !profiles_.empty();
        if (visible()) layoutHome(); // the number may be wider now
    }

    void updateMedia() {
        const auto *player = media() ? media()->active() : nullptr;
        if (player) {
            song_->setText(menus::oneLine(player->title.empty() ? player->identity : player->title));
            artist_->setText(menus::oneLine(player->artist.empty() ? player->album : player->artist));
            if (artUrl_ != player->artUrl) {
                artUrl_ = player->artUrl;
                const double scale = surface_->displayScale();
                const bool local = artUrl_.starts_with("file://") || artUrl_.starts_with("/");
                cover_->setImage(local ? imageOf(iconResolver().load(artUrl_, int(std::ceil(kMedia * scale))), scale) : nullptr);
                cover_->setHidden(!cover_->image());
                note_->setHidden(bool(cover_->image()));
            }
            play_->setSymbol(player->playing() ? "pause.fill" : "play.fill");
            play_->setEnabled(player->playing() ? player->canPause : player->canPlay);
            previous_->setHidden(!player->canGoPrevious);
            next_->setHidden(!player->canGoNext);
        }
        setShown(MediaLine, player);
        if (visible()) readPosition();
    }

    // Players do not announce where they are. They are asked while something plays and the bar is in sight, as often as the
    // bar moves by a pixel but not more than once a second.
    void readPosition() {
        clock_->stop();
        const auto *player = media() ? media()->active() : nullptr;
        if (!player || !visible() || detail_) return;
        if (player->lengthUs <= 0) return position_->setProgress(0);
        media()->queryPosition([this, life = std::weak_ptr(lifetime_), length = double(player->lengthUs)](int64_t position) {
            if (!life.expired() && visible()) position_->setProgress(float(std::clamp(double(position) / length, 0., 1.)));
        });
        if (!player->playing()) return;
        const double pixels = (kEnd - kPad) * surface_->displayScale();
        clock_->start(std::chrono::milliseconds(std::max<int64_t>(1000, int64_t(double(player->lengthUs) / 1000 / pixels))));
    }

    // ---- The keyboard ----

    bool keyPressed(const wl::KeyInput &key) {
        if (!key.pressed || !visible()) return false;
        const bool back = (key.modifiers & wl::ModifierShift) != 0;
        switch (key.keysym) {
        case XKB_KEY_Escape:
            if (detail_) this->back();
            else close();
            return true;
        case XKB_KEY_Down: return step(1);
        case XKB_KEY_Up: return step(-1);
        case XKB_KEY_Tab: return step(back ? -1 : 1);
        case XKB_KEY_ISO_Left_Tab: return step(-1);
        case XKB_KEY_Left:
            if (detail_) this->back();
            else adjust(-1);
            return true;
        case XKB_KEY_Right:
            if (!detail_) adjust(1);
            return true;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter: return key.repeats || activate(true);
        case XKB_KEY_space: return key.repeats || activate(false);
        case XKB_KEY_Delete:
            if (const Entry *entry = detail_ && detail_->focus >= 0 ? detail_->at(size_t(detail_->focus)) : nullptr; entry && entry->remove)
                surface_->post(entry->remove);
            return true;
        default: return false;
        }
    }

    // -1 is nowhere, and after the lines come the two buttons at the top
    void setFocus(int next) {
        const auto mark = [this](int index, bool focused) {
            if (index < 0) return;
            if (index >= kLines) (index == kLines ? settings_ : session_)->setFocused(focused);
            else lines_[size_t(index)].view->setFocused(focused);
        };
        mark(focus_, false);
        focus_ = next;
        mark(next, true);
        if (next >= 0 && next < kLines) menus::reveal(*scroll_, menus::frameOf(*lines_[size_t(next)].view));
        else if (next >= kLines) scroll_->setContentOffset({});
    }

    bool step(int direction) {
        if (detail_) {
            detail_->moveFocus(detail_->focus < 0 ? 0 : detail_->focus + direction);
            return true;
        }
        std::vector<int> order{kLines, kLines + 1};
        for (int index = 0; index < kLines; ++index)
            if (lines_[size_t(index)].shown) order.push_back(index);
        const auto here = std::ranges::find(order, focus_);
        const int at = here == order.end() ? (direction > 0 ? 0 : int(order.size())) : int(here - order.begin());
        setFocus(order[size_t(std::clamp(at + direction, 0, int(order.size()) - 1))]);
        return true;
    }

    void adjust(int step) {
        if (focus_ >= 0 && focus_ < kLines && lines_[size_t(focus_)].adjust && system()) lines_[size_t(focus_)].adjust(step);
    }

    bool activate(bool enter) {
        if (detail_) {
            const Entry *entry = detail_->focus >= 0 ? detail_->at(size_t(detail_->focus)) : nullptr;
            if (entry && entry->change) surface_->post([change = entry->change, on = !entry->on] { change(on); });
            else if (entry && entry->choose) surface_->post(entry->choose);
            return true;
        }
        if (focus_ == kLines) settings();
        else if (focus_ > kLines) session();
        else if (focus_ >= 0) {
            const auto &line = lines_[size_t(focus_)];
            const Run run = enter && line.enter ? line.enter : line.space ? line.space : line.enter;
            if (run) run();
        }
        return true;
    }

    // ---- The pages ----

    bool on(Page page) const { return detail_ && detail_->page == page; }

    void setBusy(bool busy) {
        detail_->busy = busy;
        if (busy) {
            busyTimer_->start(kSpinnerDelay);
        } else {
            busyTimer_->stop();
            detail_->setBusy(false);
        }
    }

    void showBusy() {
        if (!detail_ || !detail_->busy) return;
        if (detail_->connecting.empty()) detail_->setBusy(true);
        else showRows();
    }

    void endPage() {
        if (!detail_) return;
        ++detail_->request;
        detail_->connecting.clear();
        setBusy(false);
    }

    ViewController::Completion transition() {
        moving_ = true;
        return [this, life = std::weak_ptr(lifetime_)](bool) {
            if (life.expired()) return;
            moving_ = false;
            if (nav_->topViewController() == home_) {
                detail_.reset();
                readPosition();
            }
            if (std::exchange(pendingBack_, false) && detail_) back(visible());
        };
    }

    void resetNavigation() {
        if (detail_) back(false);
    }

    void back(bool animated = true) {
        if (!detail_) return;
        endPage();
        if (moving_) {
            pendingBack_ = true;
            return;
        }
        nav_->popToRootViewController(animated, transition());
    }

    void show(Page page) {
        if (moving_ || !visible() || detail_) return;
        static constexpr const char *names[] = {"Wi-Fi", "블루투스", "알림", "소리 출력"};
        clock_->stop();
        detail_ = make_shared<Detail>(page);
        auto &root = *detail_->controller->view();
        root.setFrame(home_->view()->bounds());
        detail_->build(detail_, names[size_t(page)], [this] { back(); });
        if (page == Page::Inbox) {
            detail_->clear = PanelButton::create({.title = "모두 지우기", .symbol = {}}, [this] { if (notifications()) notifications()->clear(); });
            const double width = detail_->clear->fittingWidth();
            put(root, detail_->clear, {kEnd - width, kPad, width, 28});
        } else if (page == Page::Wifi || page == Page::Audio) {
            detail_->refresh = put(root, PanelButton::round("arrow.clockwise", 28, 12, [this] { reload(true); }), {kEnd - 28, kPad, 28, 28});
        }
        reload(true);
        nav_->pushViewController(detail_->controller, true, transition());
    }

    // The switch the page is about, and below it what can be said when there is no list
    std::vector<Entry> head(const std::string &message = {}) {
        std::vector<Entry> entries;
        const auto add = [&](const char *title, const char *symbol, bool on, Page page) {
            Entry entry;
            entry.kind = Entry::Kind::Toggle;
            entry.id = "#switch";
            entry.title = title;
            entry.symbol = symbol;
            entry.on = on;
            entry.change = [this, page](bool enabled) { setService(page, enabled); };
            entries.push_back(std::move(entry));
        };
        if (on(Page::Wifi) && system() && system()->network().available) add("Wi-Fi 사용", networkOn_ ? "wifi" : "wifi.slash", networkOn_, Page::Wifi);
        if (on(Page::Bluetooth) && system() && system()->bluetooth().available)
            add("블루투스 사용", "bluetooth", system()->bluetooth().powered, Page::Bluetooth);
        if (on(Page::Inbox) && notifications()) add("방해 금지", "moon.fill", notifications()->dnd(), Page::Inbox);
        if (!message.empty()) {
            Entry entry;
            entry.kind = Entry::Kind::Message;
            entry.id = "#message";
            entry.title = message;
            entries.push_back(std::move(entry));
        }
        return entries;
    }

    // Each reply belongs to one visit and one request: closing, switching a radio and asking again retire what is
    // still on its way.
    void reload(bool rescan) {
        if (!detail_ || !visible()) return;
        auto &page = *detail_;
        page.failure.clear();
        page.needsPassword.clear();
        page.connecting.clear();
        const auto request = ++page.request;
        setBusy(false);
        if (on(Page::Inbox)) return showNotices();
        if (on(Page::Bluetooth)) {
            page.rows = system() ? menus::bluetoothRows(system()->bluetooth()) : std::vector<menus::DetailRow>{};
            return showRows();
        }
        if (on(Page::Wifi) && (!system() || !networkOn_)) {
            page.rows.clear();
            return showRows();
        }
        setBusy(true);
        showRows();
        auto done = [this, weak = std::weak_ptr(detail_), request](std::vector<menus::DetailRow> rows) {
            const auto page = weak.lock();
            if (!page || page->request != request) return;
            setBusy(false);
            page->rows = std::move(rows);
            showRows();
        };
        if (on(Page::Audio)) {
            if (!outputs_) outputs_ = std::make_unique<menus::AudioOutputs>(context_.app.loop());
            outputs_->read(std::move(done));
        } else {
            system()->listWifi(rescan, [done = std::move(done)](bool, std::vector<os_services::WifiNetwork> networks) {
                done(menus::wifiRows(std::move(networks)));
            });
        }
    }

    std::string emptyMessage() const {
        const bool wifi = on(Page::Wifi);
        if (on(Page::Audio)) return detail_->busy ? "소리 출력을 확인하고 있어요." : "쓸 수 있는 소리 출력이 없어요.";
        const bool available = system() && (wifi ? system()->network().available : system()->bluetooth().available);
        if (!available) return wifi ? "이 기기에서 Wi-Fi를 사용할 수 없어요." : "이 기기에서 블루투스를 사용할 수 없어요.";
        if (!(wifi ? networkOn_ : system()->bluetooth().powered)) return wifi ? "켜면 주변 네트워크가 보여요." : "켜면 등록된 기기가 보여요.";
        return !wifi ? "등록된 기기가 없어요." : detail_->busy ? "네트워크를 찾고 있어요." : "주변에 네트워크가 없어요.";
    }

    void showRows() {
        auto &page = *detail_;
        auto entries = head(page.rows.empty() ? emptyMessage() : "");
        for (const auto &row : page.rows) {
            Entry entry;
            entry.id = row.id;
            entry.title = menus::oneLine(row.title);
            entry.symbol = row.symbol;
            entry.active = row.active;
            if (on(Page::Wifi)) {
                entry.detail = std::string(row.active ? "연결됨 · " : "") + (row.locked ? "보안 네트워크" : "개방형 네트워크");
                if (!row.active) entry.value = row.status;
            } else if (on(Page::Bluetooth)) {
                entry.detail = !row.active ? "연결 안 됨" : row.status == "연결됨" ? row.status : "연결됨 · " + row.status;
            } else if (row.active) {
                entry.detail = "사용 중";
            }
            if (row.id == page.connecting) {
                entry.busy = true;
                entry.detail = on(Page::Audio) ? "바꾸는 중" : row.active ? "연결을 끊는 중" : "연결하는 중";
            } else if (row.id == page.failure) {
                entry.detail = page.needsPassword == row.id ? "암호가 필요해요. 한 번 더 누르면 설정에서 연결할 수 있어요."
                               : on(Page::Audio)            ? "출력을 바꾸지 못했어요. 한 번 더 눌러 주세요."
                                                            : "연결하지 못했어요. 한 번 더 눌러 주세요.";
            }
            entry.choose = [this, row] { choose(row); };
            entries.push_back(std::move(entry));
        }
        page.show(std::move(entries));
    }

    void choose(const menus::DetailRow &row) {
        if (!detail_ || moving_ || detail_->busy || !system()) return;
        if (on(Page::Wifi) && detail_->needsPassword == row.id) return settings();
        if (!on(Page::Bluetooth) && row.active) return;
        detail_->failure.clear();
        detail_->needsPassword.clear();
        detail_->connecting = row.id;
        setBusy(true);
        auto done = [this, weak = std::weak_ptr(detail_), request = ++detail_->request, id = row.id](bool ok) {
            const auto page = weak.lock();
            if (!page || page->request != request) return;
            page->connecting.clear();
            setBusy(false);
            if (ok) return reload(false);
            page->failure = id;
            showRows();
        };
        if (on(Page::Audio)) {
            outputs_->select(row.id, std::move(done));
        } else if (on(Page::Bluetooth)) {
            system()->connectBluetooth(row.id, !row.active, std::move(done));
        } else {
            system()->connectWifi(row.id, [weak = std::weak_ptr(detail_), request = detail_->request, row,
                                           done = std::move(done)](bool ok, const std::string &reason) {
                if (const auto page = weak.lock(); page && page->request == request && !ok &&
                    (row.locked || reason.find("Secrets") != std::string::npos)) page->needsPassword = row.id;
                done(ok);
            });
        }
    }

    void showNotices() {
        auto *service = notifications();
        const bool none = !service || service->history().empty();
        auto entries = head(none ? "새 알림이 없어요." : "");
        if (service) {
            const auto now = menus::wallClockMs();
            const double scale = surface_->displayScale();
            for (const auto &note : service->history()) {
                Entry entry;
                entry.kind = Entry::Kind::Notice;
                entry.id = std::to_string(note.id);
                entry.title = menus::oneLine(note.summary.empty() ? note.appName : note.summary);
                entry.detail = std::string(menus::trimmed(note.body));
                entry.value = (note.summary.empty() || note.appName.empty() ? "" : menus::oneLine(note.appName) + " · ") + menus::ago(note.receivedMs, now);
                entry.symbol = "bell";
                entry.picture = imageOf(os_services::NotificationService::icon(note, int(std::ceil(20 * scale)), iconResolver()), scale);
                // Not from inside the line that goes away with it
                entry.remove = [this, service, id = note.id] { surface_->post([service, id] { service->remove(id); }); };
                if (!note.closed && note.hasDefaultAction) {
                    entry.choose = [this, service, id = note.id] {
                        close();
                        service->invokeAction(id);
                    };
                }
                entries.push_back(std::move(entry));
            }
        }
        detail_->clear->setHidden(none);
        detail_->show(std::move(entries));
    }

    ShellContext &context_;
    std::optional<bool> appearance_;
    shared_ptr<int> lifetime_ = make_shared<int>();
    // Made when the panel first opens, not before; the outputs when their page does
    std::unique_ptr<menus::PanelSurface> surface_;
    std::unique_ptr<menus::AudioOutputs> outputs_;
    std::unique_ptr<wl::Timer> busyTimer_, goneTimer_, clock_;
    menus::Connections connections_;
    std::unique_ptr<os_services::IconResolver> fallbackIcons_;

    menus::Glass glass_;
    shared_ptr<View> body_;
    shared_ptr<NavigationController> nav_;
    shared_ptr<ViewController> home_;
    shared_ptr<Detail> detail_;
    shared_ptr<ScrollView> scroll_;
    std::array<Line, kLines> lines_;
    std::array<ConnectionLine, menus::kConnections> links_;
    std::array<std::string, menus::kConnections> errors_;
    std::array<shared_ptr<LevelSlider>, 2> sliders_;
    shared_ptr<Label> percent_, time_, song_, artist_;
    shared_ptr<PanelButton> settings_, session_, theme_, mute_, outputsButton_, previous_, play_, next_;
    shared_ptr<ProgressView> charge_, position_;
    shared_ptr<menus::PanelSegments> segments_;
    shared_ptr<View> note_;
    shared_ptr<ImageView> cover_;
    std::vector<menus::PowerProfile> profiles_;
    std::string artUrl_;
    int focus_ = -1;
    unsigned turn_ = 0;
    uint64_t retiredFrames_ = 0;
    bool battery_ = false, leaving_ = false, moving_ = false, pendingBack_ = false, networkOn_ = false;
};

ControlCenterPanel::ControlCenterPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
ControlCenterPanel::~ControlCenterPanel() = default;

void ControlCenterPanel::open() { if (impl_) impl_->open(); }
void ControlCenterPanel::close() { if (impl_) impl_->close(); }
void ControlCenterPanel::toggle() { setVisible(!isVisible()); }
void ControlCenterPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->appearance_ = lightMode;
    if (impl_->surface_) impl_->surface_->setAppearance(lightMode);
}
void ControlCenterPanel::setVisible(bool visible) { if (visible) open(); else close(); }
bool ControlCenterPanel::isVisible() const { return impl_ && impl_->visible(); }
void ControlCenterPanel::shutdown() { impl_.reset(); }
uiui::LinuxHost *ControlCenterPanel::host() const { return impl_ && impl_->surface_ ? &impl_->surface_->host() : nullptr; }
uint64_t ControlCenterPanel::retiredFrames() const { return impl_ ? impl_->retiredFrames_ : 0; }

} // namespace os_shell
