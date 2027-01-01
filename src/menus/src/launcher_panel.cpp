#include "os_shell/menus/launcher_panel.hpp"

#include "calculator.hpp"
#include "kit.hpp"
#include "os_shell/glass.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include "os_shell/bar/bar_model.hpp"

#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Views/CollectionViewFlowLayout/CollectionViewFlowLayout.h"

#include <malloc.h>
#include <sys/epoll.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <utility>

// One sheet: a field that never moves, and below it as many rows as there are results.
namespace os_shell {
namespace {
namespace wl = uiui::wayland;
using menus::PanelButton;
using menus::put;
using uiui::FontWeight;
using uiui::View;

// ---- Measures ----

using menus::Entry;
using Kind = Entry::Kind;

constexpr int kWidth = 528, kHeight = 490;
constexpr double kPad = 24, kEnd = kWidth - kPad;
constexpr double kField = 34, kResults = kPad + kField + 10, kFoot = 14;
constexpr double kRow = 38, kAnswer = 68, kNotice = 28;
constexpr double kPillInset = 16;
constexpr double kIcon = 24, kIconMiddle = 45, kText = 66, kRowEnd = kEnd - 8; // the icons below the magnifying glass
constexpr double kCopyWidth = 54;

const char *verb(Kind kind) {
    switch (kind) {
        case Kind::Window: return "전환";
        case Kind::App: return "열기";
        case Kind::Task: return "보기";
        case Kind::Calculation: return "복사";
        case Kind::Agent: break; // its title says it
    }
    return "";
}

double heightOf(const Entry &entry) { return entry.kind == Kind::Calculation ? kAnswer : kRow; }

// Only what is seen is grouped: the exact result, with its sign and exponent, is what gets copied.
std::string answerText(const std::string &answer) {
    std::string text;
    const auto isDigit = [](char ch) { return ch >= '0' && ch <= '9'; };
    const size_t end = std::min(answer.size(), answer.find_first_of(".eE"));
    for (size_t i = 0; i < answer.size(); ++i) {
        text += answer[i] == '-' ? "\u2212" : std::string(1, answer[i]);
        if (i + 1 < end && (end - i - 1) % 3 == 0 && isDigit(answer[i])) text += ',';
    }
    return text;
}

// One line about a formula without a result, and nothing about text that is no formula.
const char *formulaProblem(std::string_view query) {
    std::string product;
    bool digit = false, operation = false;
    for (size_t i = 0; i < query.size(); ++i) {
        const auto rest = query.substr(i);
        const char c = query[i];
        if (rest.starts_with("×") || rest.starts_with("÷")) {
            product += '*';
            operation |= digit;
            ++i;
        } else if (c >= '0' && c <= '9') {
            digit = true;
            product += c;
        } else if (std::string_view("+-*/%^xX").find(c) != std::string_view::npos) {
            operation |= digit;
            product += c == '/' ? '*' : c;
        } else if (std::string_view(" ,.()=").find(c) != std::string_view::npos) {
            product += c;
        } else {
            return nullptr;
        }
    }
    if (!operation || menus::calculate(query)) return nullptr;
    // What works with every division turned into a product had nothing wrong but its divisor
    if (menus::calculate(product)) return "영으로는 나눌 수 없습니다";
    const char last = menus::trimmed(query).back();
    const bool open = std::ranges::count(query, '(') > std::ranges::count(query, ')');
    return open || std::string_view("+-*/^xX(").find(last) != std::string_view::npos || uint8_t(last) >= 0x80
               ? "식을 끝까지 입력하면 결과가 나옵니다"
               : "계산할 수 없는 식입니다";
}

// ---- Results ----

class ResultCell final : public uiui::CollectionViewCell {
public:
    void show(const Entry &entry, std::shared_ptr<const uiui::Image> icon, bool showsVerb) {
        prepare();
        entry_ = entry;
        const bool answer = entry.kind == Kind::Calculation, agent = entry.kind == Kind::Agent;
        const bool detailed = !agent && !entry.detail.empty() && entry.detail != entry.title;
        showsVerb_ = showsVerb && !answer && !agent;
        const double middle = answer ? 42 : kRow / 2;
        icon_->setFrame({kIconMiddle - kIcon / 2, middle - kIcon / 2, kIcon, kIcon});
        symbol_->setFrame(menus::frameOf(*icon_));
        symbol_->setHidden(bool(icon));
        icon_->setHidden(!icon);
        icon_->setImage(std::move(icon));
        symbol_->show(answer ? "equal" : agent ? "message" : entry.kind == Kind::Window ? "macwindow" : "square.grid.2x2");
        copy_->setHidden(!answer);
        copy_->setFrame({kRowEnd - kCopyWidth, middle - 14, kCopyWidth, 28});
        detail_->setHidden(!detailed);
        const double room = (answer ? kRowEnd - kCopyWidth - 16 : showsVerb_ ? kRowEnd - 40 : kRowEnd) - kText;
        if (answer) {
            detail_->setText("계산 결과");
            detail_->setFrame({kText, 8, room, 15});
            title_->setText(answerText(entry.id));
            title_->setFont(uiui::Font::systemFont(27, FontWeight::Semibold));
            if (const double width = menus::textWidth(*title_); width > room)
                title_->setFont(uiui::Font::systemFont(std::max(17.0, std::floor(27 * room / width)), FontWeight::Semibold));
            title_->setFrame({kText, 24, room, 36});
        } else {
            title_->setFont(uiui::Font::systemFont(12.5, FontWeight::Medium));
            title_->setText(agent ? "에이전트에 질문하기" : entry.title);
            title_->setFrame({kText, detailed ? 3. : 11., room, 17});
            detail_->setText(entry.detail);
            detail_->setFrame({kText, 20, room, 15});
        }
        style();
    }

    void setSelected(bool selected) override {
        const bool changed = selected != isSelected();
        CollectionViewCell::setSelected(selected);
        if (changed) style();
    }

    void prepareForReuse() override {
        CollectionViewCell::prepareForReuse();
        icon_->setImage(nullptr);
    }

    std::function<void()> copied;

private:
    void prepare() {
        if (icon_->superview()) return;
        icon_->setContentGravity(ipr::ContentGravity::ResizeAspect);
        icon_->setUserInteractionEnabled(false);
        copy_->setAction([this] { if (copied) copied(); });
        const auto body = contentView();
        for (const std::shared_ptr<View> &view :
             std::initializer_list<std::shared_ptr<View>>{icon_, symbol_, title_, detail_, verb_, copy_})
            body->addSubview(view);
        verb_->setFrame({kRowEnd - 60, 0, 60, kRow});
        setBackgroundConfiguration(uiui::BackgroundConfiguration::clear());
    }

    void style() {
        verb_->setHidden(!showsVerb_ || !isSelected());
        verb_->setText(verb(entry_.kind));
        // Return copies while the answer is chosen
        copy_->setLook(isSelected() ? PanelButton::Look::Solid : PanelButton::Look::Fill);
    }

    Entry entry_;
    bool showsVerb_ = false;
    std::shared_ptr<uiui::ImageView> icon_ = std::make_shared<uiui::ImageView>();
    std::shared_ptr<menus::SymbolView> symbol_ = menus::SymbolView::create();
    std::shared_ptr<uiui::Label> title_ = menus::makeLabel(12.5, FontWeight::Medium),
                                 detail_ = menus::makeLabel(11, FontWeight::Medium, menus::tone::sub()),
                                 verb_ = menus::makeLabel(11, FontWeight::Medium, menus::tone::sub(), uiui::TextAlignment::Right);
    std::shared_ptr<PanelButton> copy_ = PanelButton::create({.title = "복사", .symbol = {}});
};

// One collection owns scrolling, reuse and hit testing.
class Results final : public uiui::CollectionViewDataSource,
                      public uiui::CollectionViewDelegateFlowLayout,
                      public uiui::PointerInteractionDelegate {
public:
    explicit Results(ShellContext &context) : icons(context, 32) {}

    void set(std::vector<Entry> next) {
        entries = std::move(next);
        tops.clear();
        double y = 0;
        for (const auto &entry : entries) {
            tops.push_back(y);
            y += heightOf(entry);
        }
        height = y;
        mixed = std::ranges::any_of(entries, [this](const auto &entry) { return entry.kind != entries.front().kind; });
    }
    ipr::Rect row(size_t i) const { return {0, tops[i], double(kWidth), heightOf(entries[i])}; }

    size_t numberOfItemsInSection(uiui::CollectionView &, size_t) override { return entries.size(); }
    std::optional<ipr::Size> sizeForItemAtIndexPath(uiui::CollectionView &, uiui::CollectionViewLayout &,
                                                  const uiui::IndexPath &path) override {
        if (path.item >= entries.size()) return ipr::Size{double(kWidth), kRow};
        return row(path.item).size;
    }
    std::shared_ptr<uiui::CollectionViewCell> cellForItemAtIndexPath(uiui::CollectionView &list,
                                                                    const uiui::IndexPath &path) override {
        auto cell = list.dequeueReusableCell<ResultCell>("result", path);
        const auto &entry = entries[path.item];
        const auto &id = entry.kind == Kind::App ? entry.id : entry.icon;
        cell->copied = [this, index = path.item] { activate(index); };
        cell->show(entry, entry.kind == Kind::App || entry.kind == Kind::Window ? icons.app(id, kIcon, scale) : nullptr, mixed);
        return cell;
    }

    void didSelectItemAtIndexPath(uiui::CollectionView &, const uiui::IndexPath &path) override { activate(path.item); }
    void scrollViewDidScroll(uiui::ScrollView &) override { scrolled(); }

    std::shared_ptr<uiui::PointerRegion> regionForRequest(uiui::PointerInteraction &interaction,
            const uiui::PointerRegionRequest &request, const std::shared_ptr<uiui::PointerRegion> &) override {
        const auto list = std::static_pointer_cast<uiui::CollectionView>(interaction.view());
        const auto path = list->indexPathForItemAtPoint(request.location);
        if (!path || path->item >= entries.size()) return {};
        // A new query, or an arrow key that scrolled the list, can move content under a still pointer.
        const auto offset = list->contentOffset();
        if (pointer.moved({request.location.x - offset.x, request.location.y - offset.y})) hover(path->item);
        return uiui::PointerRegion::regionWithRect(row(path->item), std::to_string(path->item));
    }

    menus::IconCache icons;
    menus::HoverFilter pointer;
    std::vector<Entry> entries;
    std::vector<double> tops;
    double height = 0, scale = 1;
    // Return does different things on different rows, so the chosen one says which
    bool mixed = false;
    std::function<void(size_t)> activate, hover;
    std::function<void()> scrolled;
};

// Watch the asynchronous clipboard child only after the first copy. A minus sign in a result is data.
struct Clipboard {
    explicit Clipboard(wl::EventLoop &loop) {
        watch = loop.watch(reactor.fd(), EPOLLIN, [this](uint32_t) { reactor.dispatch(); });
    }
    os_services::Reactor reactor;
    os_services::ProcessRunner processes{reactor};
    std::unique_ptr<wl::EventLoop::Watch> watch;
};

// What the bar leaves of the output that has the focus. A layer's margin already starts there.
double workHeight(const ShellServices &services) {
    double height = 800;
    if (services.hypr && !services.hypr->monitors().empty()) {
        const auto &monitors = services.hypr->monitors();
        auto it = std::ranges::find_if(monitors, &os_services::HyprMonitor::focused);
        if (it == monitors.end()) it = monitors.begin();
        height = (it->transform % 2 ? it->width : it->height) / (it->scale > 0 ? it->scale : 1);
    }
    if (const auto *system = services.system) {
        const auto &prefs = system->barPrefs();
        if (!prefs.autoHide && (prefs.edge == "top" || prefs.edge == "bottom")) height -= bar::barDepth(false);
    }
    return height;
}
} // namespace

struct LauncherPanel::Impl {
    explicit Impl(ShellContext &context) : context_(context) {}

    void build(View &root) {
        glass_ = menus::makeGlass();
        root.addSubview(glass_.sheet);
        auto &body = *glass_.body;
        field_ = put(body, menus::makeField("앱, 창 또는 계산식"), {kPad, kPad, kEnd - kPad, kField});
        field_->setContentInsets({0, 14, 0, 38});
        field_->setOnChange([this](auto &) { if (visible()) refresh(); });
        field_->setOnSubmit([this](auto &) { activate(selected_); });
        field_->setOnCancel([this](auto &) { close(); });

        clear_ = put(body, PanelButton::round("xmark", 26, 11, [this] {
            field_->setText({});
            field_->becomeFirstResponder();
            surface_->host().textInputStateDidChange();
            refresh();
        }, PanelButton::Look::Plain), {kEnd - 30, kPad + 4, 26, 26});

        notice_ = put(body, menus::makeLabel(11.5, FontWeight::Medium, menus::tone::sub()), {kPad + 14, kResults, kEnd - kPad - 28, kNotice - 8});

        results_ = std::make_shared<Results>(context_);
        results_->activate = [this](size_t index) { activate(index); };
        results_->hover = [this](size_t index) { select(index, false); };
        results_->scrolled = [this] { placeLens(); };
        auto layout = std::make_shared<uiui::CollectionViewFlowLayout>();
        layout->setMinimumLineSpacing(0);
        layout->setMinimumInteritemSpacing(0);
        layout->setItemSize({kWidth, kRow});
        list_ = std::make_shared<uiui::CollectionView>(layout);
        list_->registerCellClass<ResultCell>("result");
        list_->setDataSource(results_);
        list_->setDelegate(results_);
        list_->setDelaysContentTouches(false);
        list_->setAlwaysBounceVertical(false);
        list_->setBounces(false);
        list_->setShowsHorizontalScrollIndicator(false);
        list_->setContentInsetAdjustmentBehavior(uiui::ScrollViewContentInsetAdjustmentBehavior::Never);
        list_->topEdgeEffect().setStyle(uiui::ScrollEdgeEffectStyle::Soft);
        list_->setClipsToBounds(true);
        auto interaction = std::make_shared<uiui::PointerInteraction>(results_);
        interaction->setPausesPointerUpdatesWhilePanning(false);
        list_->addInteraction(interaction);
        body.addSubview(list_);

        // The mark of the chosen row stands still below the scrolling letters
        auto track = std::make_shared<View>();
        track->setUserInteractionEnabled(false);
        list_->setBackgroundView(track);
        lens_ = menus::makePill();
        track->addSubview(lens_);
    }

    void placeLens() {
        if (!lens_) return;
        // The answer is marked by its solid button
        const bool shown = selected_ < results_->entries.size() && results_->entries[selected_].kind != Kind::Calculation;
        lens_->setHidden(!shown);
        if (!shown) return;
        const auto row = results_->row(selected_);
        menus::placePill(*lens_, {kPillInset, row.origin.y - list_->contentOffset().y, kWidth - 2 * kPillInset, row.size.height});
    }

    void mark() {
        std::optional<uiui::IndexPath> path;
        if (selected_ < results_->entries.size()) path = uiui::IndexPath{0, selected_};
        list_->selectItemAtIndexPath(path, false, uiui::CollectionViewScrollPosition::None);
        placeLens();
    }

    void select(size_t index, bool keyboard) {
        if (!visible() || index >= results_->entries.size()) return;
        if (keyboard) {
            pinned_ = true;
            menus::reveal(*list_, results_->row(index));
        }
        if (index == selected_) return;
        selected_ = index;
        mark();
    }

    // The text keeps its place. Below it, one line when there is nothing to choose, and as many rows as there are.
    void refresh(bool force = false) {
        const auto query = field_->displayText();
        const auto *apps = context_.services.apps;
        const auto *hypr = context_.services.hypr;
        static const std::vector<os_services::HyprWindow> noWindows;
        auto entries = menus::launcherResults(query, hypr ? hypr->windows() : noWindows, apps);
        const bool blank = menus::trimmed(query).empty();
        if (blank && entries.empty() && apps) {
            for (const auto *app : apps->recent(4)) entries.push_back(menus::appEntry(*app));
        }
        const char *notice = blank ? nullptr : formulaProblem(query);
        if (!notice && blank && entries.empty()) notice = "열린 창이 없습니다";
        if (!notice && !blank && entries.size() == 1 && entries[0].kind == Kind::Agent) notice = "일치하는 앱이나 창이 없습니다";
        clear_->setHidden(query.empty());
        const bool sameNotice = notice ? noticeText_ == notice : noticeText_.empty();
        const bool sameQuery = query == query_ && !force;
        if (!force && sameNotice && entries == results_->entries) {
            query_ = query;
            return;
        }
        // What the arrow keys went to stays chosen while it is still among the results
        size_t next = 0;
        if ((sameQuery || pinned_) && selected_ < results_->entries.size()) {
            const auto &old = results_->entries[selected_];
            const auto match = std::ranges::find_if(entries, [&](const auto &entry) {
                return old.kind == entry.kind && (old.kind == Kind::Agent || old.id == entry.id);
            });
            if (match != entries.end()) next = size_t(match - entries.begin());
            else pinned_ = false;
        }
        query_ = query;
        selected_ = next;
        results_->scale = surface_->displayScale();
        results_->set(std::move(entries));

        noticeText_ = notice ? notice : "";
        notice_->setHidden(!notice);
        const double top = kResults + (notice ? kNotice : 0);
        if (notice) notice_->setText(noticeText_);
        const double height = std::min(results_->height, limit_ - top - kFoot);
        const double total = top + height + kFoot;
        glass_.setFrame({0, 0, kWidth, total});
        surface_->setInputRegion(std::vector<wl::Rect>{{0, 0, kWidth, total}});
        list_->reloadData();
        list_->setHidden(results_->entries.empty());
        if (!results_->entries.empty()) {
            list_->setFrame({0, top, kWidth, height});
            list_->topEdgeEffect().setHidden(results_->height <= height);
            if (!sameQuery) list_->setContentOffset({});
            menus::reveal(*list_, results_->row(selected_));
        }
        mark();
    }

    void activate(size_t index) {
        if (!visible() || index >= results_->entries.size()) return;
        // Results can be recycled as soon as the field resigns focus. Keep just the stable identifier.
        const auto &entry = results_->entries[index];
        surface_->dismiss([this, kind = entry.kind, id = entry.id] {
            switch (kind) {
                case Kind::Window:
                    if (auto *hypr = context_.services.hypr) hypr->focusWindow(id);
                    break;
                case Kind::App:
                    if (auto *apps = context_.services.apps) {
                        if (const auto *app = apps->byId(id)) apps->launch(*app);
                    }
                    break;
                case Kind::Agent:
                    if (context_.actions.openQuickAgent) context_.actions.openQuickAgent(id);
                    break;
                case Kind::Calculation:
                    if (!clipboard_) clipboard_ = std::make_unique<Clipboard>(context_.app.loop());
                    clipboard_->processes.detach({"wl-copy", "--", id});
                    break;
                case Kind::Task:
                    if (context_.actions.openAgentHub) context_.actions.openAgentHub(id);
                    break;
            }
        });
    }

    bool key(const wl::KeyInput &input) {
        if (!visible() || !input.pressed || input.modifiers & (wl::ModifierAlt | wl::ModifierLogo)) return false;
        const auto sym = input.keysym;
        if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && input.modifiers & wl::ModifierShift) {
            const std::string prompt(menus::trimmed(field_->displayText()));
            if (!input.repeats && context_.actions.openQuickAgent) {
                surface_->dismiss([open = context_.actions.openQuickAgent, prompt] { open(prompt); });
            }
            return true;
        }
        const auto count = results_->entries.size();
        if (count && (sym == XKB_KEY_Up || sym == XKB_KEY_KP_Up || sym == XKB_KEY_ISO_Left_Tab ||
                      (sym == XKB_KEY_Tab && input.modifiers & wl::ModifierShift))) {
            select((selected_ + count - 1) % count, true);
        } else if (count && (sym == XKB_KEY_Down || sym == XKB_KEY_KP_Down || sym == XKB_KEY_Tab)) {
            select((selected_ + 1) % count, true);
        } else {
            // The native field flushes the IME and its pending change notification before onSubmit.
            return false;
        }
        return true;
    }

    void open() {
        if (visible()) return;
        const double work = workHeight(context_.services);
        const double top = std::round(.22 * work);
        limit_ = std::clamp(work - top - menus::kMargin, kResults + kAnswer + kFoot, double(kHeight));
        if (!surface_) {
            wl::LayerConfig config;
            config.nameSpace = "os-launcher";
            config.layer = wl::Layer::Overlay;
            config.anchors = wl::AnchorTop;
            config.size = {kWidth, kHeight};
            config.keyboard = wl::KeyboardInteractivity::Exclusive;
            // The surface keeps a constant buffer. The one glass card and its input region follow the results.
            surface_ = std::make_unique<menus::PanelSurface>(context_, config, [this](View &root) { build(root); },
                                                             std::nullopt);
            surface_->host().setGlassProfile(glass_.sheet, kGlassProfile);
            surface_->host().setAdaptiveAppearance(true);
            // Let Wayland draw the cursor and UiUi arbitrate native hover regions.
            surface_->host().windowScene()->setDrawsPointer(false);
            surface_->host().windowScene()->setPointerLocked(false);
            surface_->host().setKeyHandler([this](const auto &input) { return key(input); });
            surface_->onHidden = [this] {
                if (lens_) lens_->forceUnliftWithoutAnimations();
                if (field_ && !field_->displayText().empty()) field_->setText({});
                if (clear_) clear_->settle();
                query_.clear();
                noticeText_.clear();
                if (results_ && list_) {
                    results_->set({});
                    list_->reloadData();
                }
                std::unordered_set<std::string> keep;
                if (auto *apps = context_.services.apps) {
                    keep.insert(apps->pinnedIds().begin(), apps->pinnedIds().end());
                    apps->icons().trimImages();
                }
                if (results_) results_->icons.pruneExcept(keep);
            };
            surface_->onIdle = [this] { teardown(); };
            if (appearance_) surface_->setAppearance(*appearance_);
            if (auto *hypr = context_.services.hypr)
                connections_.on(hypr->changed, [this] { if (visible()) refresh(); });
            if (auto *apps = context_.services.apps) {
                connections_.on(apps->changed, [this] { if (visible()) refresh(); });
                connections_.on(apps->iconThemeChanged, [this] {
                    results_->icons.clear();
                    if (visible()) refresh(true);
                });
            }
        }
        auto config = surface_->config();
        config.margins.top = int32_t(top);
        surface_->setConfig(config);
        menus::setFieldSymbol(*field_, surface_->displayScale());
        if (!field_->displayText().empty()) field_->setText({});
        results_->pointer.reset();
        pinned_ = false;
        refresh(true);
        surface_->present();
        field_->becomeFirstResponder();
    }

    void teardown() {
        if (!surface_ || visible()) return;
        auto oldSurface = std::move(surface_);
        retiredFrames_ += oldSurface->host().surface().stats().presents;
        connections_.clear();
        lens_.reset();
        list_.reset();
        results_.reset();
        notice_.reset();
        clear_.reset();
        field_.reset();
        glass_ = {};
        oldSurface.reset();
        ::malloc_trim(0);
    }

    bool visible() const { return surface_ && surface_->isPresented(); }
    void close() { if (visible()) surface_->dismiss(); }

    ShellContext &context_;
    std::optional<bool> appearance_;
    size_t selected_ = 0;
    // The arrow keys chose the row, not the search
    bool pinned_ = false;
    double limit_ = kHeight;
    std::string query_, noticeText_;
    menus::Glass glass_;
    std::shared_ptr<uiui::LinuxTextField> field_;
    std::shared_ptr<PanelButton> clear_;
    std::shared_ptr<uiui::Label> notice_;
    std::shared_ptr<Results> results_;
    std::shared_ptr<uiui::CollectionView> list_;
    std::shared_ptr<uiui::LiquidLensView> lens_;
    std::unique_ptr<Clipboard> clipboard_;
    std::unique_ptr<menus::PanelSurface> surface_;
    menus::Connections connections_;
    uint64_t retiredFrames_ = 0;
};
LauncherPanel::LauncherPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
LauncherPanel::~LauncherPanel() = default;
void LauncherPanel::open() { if (impl_) impl_->open(); }
void LauncherPanel::close() { if (impl_) impl_->close(); }
void LauncherPanel::toggle() { setVisible(!isVisible()); }
void LauncherPanel::setVisible(bool visible) { visible ? open() : close(); }
bool LauncherPanel::isVisible() const { return impl_ && impl_->visible(); }
void LauncherPanel::setAppearance(bool light) {
    if (!impl_) return;
    if (impl_->surface_) impl_->surface_->setAppearance(light);
    else impl_->appearance_ = light;
}
uiui::LinuxHost *LauncherPanel::host() const {
    return impl_ && impl_->surface_ ? &impl_->surface_->host() : nullptr;
}
uint64_t LauncherPanel::retiredFrames() const { return impl_ ? impl_->retiredFrames_ : 0; }
void LauncherPanel::shutdown() { impl_.reset(); }

} // namespace os_shell
