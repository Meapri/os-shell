#include "os_shell/menus/launcher_panel.hpp"

#include "kit.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include <sys/epoll.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <cmath>

namespace os_shell {

using namespace uiui;
using namespace menus;
namespace wl = uiui::wayland;

namespace {
constexpr wl::Size kSize{620, 440};
constexpr double kRadius = 22;
constexpr double kFieldHeight = 62;
constexpr double kPadding = 10;
constexpr double kRowWidth = kSize.width - 2 * kPadding;
constexpr double kRowHeight = 46;
constexpr double kTitleHeight = 26;

wl::LayerConfig layerConfig() {
    return {
        .nameSpace = "os-launcher",
        .output = {},
        .layer = wl::Layer::Overlay,
        .anchors = wl::AnchorNone,
        .size = kSize,
        .exclusiveZone = 0,
        .margins = {},
        .keyboard = wl::KeyboardInteractivity::Exclusive,
    };
}

const char *hintFor(Entry::Kind kind) {
    switch (kind) {
        case Entry::Kind::Calculation: return "↵ 복사";
        case Entry::Kind::Window: return "↵ 창으로 이동";
        case Entry::Kind::Agent: return "↵ 보내기";
        default: return "↵ 열기";
    }
}
} // namespace

struct LauncherPanel::Impl {
    struct ClipboardRunner {
        os_services::Reactor reactor;
        os_services::ProcessRunner processes{reactor};
        std::unique_ptr<wl::EventLoop::Watch> watch;
        explicit ClipboardRunner(wl::EventLoop &loop)
            : watch(loop.watch(reactor.fd(), EPOLLIN, [this](uint32_t) { reactor.dispatch(); })) {}
    };

    ShellContext &context;
    IconCache icons;
    std::unique_ptr<PanelSurface> surface;
    Connections connections;
    std::optional<bool> appearanceOverride;

    // For wl-copy, which stays around to serve the clipboard; created lazily when copying
    std::unique_ptr<ClipboardRunner> clipboard;

    std::string query;
    std::vector<Entry> entries;
    std::vector<double> tops; // of the rows
    size_t selected = 0;
    double cardHeight = kFieldHeight;
    HoverFilter hover;

    std::shared_ptr<VisualEffectView> glass;
    std::shared_ptr<LinuxTextField> field;
    std::shared_ptr<View> results; // what the card's current height leaves for the list
    std::shared_ptr<ScrollView> scroll;
    std::vector<std::unique_ptr<ResultRow>> rows;
    std::vector<std::shared_ptr<Label>> titles;

    explicit Impl(ShellContext &shell) : context(shell), icons(shell, 24) {
        if (auto *apps = context.services.apps) {
            const auto refresh = [this] {
                icons.clear();
                if (surface && surface->isPresented()) rebuild();
            };
            connections.on(apps->changed, refresh);
            connections.on(apps->iconThemeChanged, refresh);
        }
        if (auto *hypr = context.services.hypr) {
            connections.on(hypr->changed, [this] {
                if (surface && surface->isPresented() && !query.empty()) rebuild();
            });
        }
    }

    void ensureSurface() {
        if (surface) return;
        surface = std::make_unique<PanelSurface>(context, layerConfig(), [&](View &root) { build(root); });
        surface->host().setGlassProfile(glass, wl::GlassProfile::Regular);
        surface->host().setKeyHandler([this](const wl::KeyInput &key) { return handleKey(key); });
        surface->onHidden = [this] { releaseTransient(); };
        if (appearanceOverride) surface->setAppearance(*appearanceOverride);
    }

    void releaseTransient() {
        icons.clear();
        for (const auto &row : rows) row->icon().show(nullptr, "");
    }

    ClipboardRunner &ensureClipboard() {
        if (!clipboard) clipboard = std::make_unique<ClipboardRunner>(context.app.loop());
        return *clipboard;
    }

    void build(View &root) {
        glass = makeGlass(kRadius);
        glass->setFrame({0, 0, double(kSize.width), kFieldHeight});
        root.addSubview(glass);
        View &card = *glass->contentView();
        field = makeField("검색, 계산 또는 에이전트에게 질문...", 20, 20);
        field->setFrame({0, 0, double(kSize.width), kFieldHeight});
        field->setOnChange([this](LinuxTextField &) { queryChanged(); });
        card.addSubview(field);

        results = std::make_shared<View>();
        results->setClipsToBounds(true);
        results->setFrame({0, kFieldHeight, double(kSize.width), 0});
        card.addSubview(results);
        auto line = makeFill(ink::hairline());
        line->setFrame({20, 0, kSize.width - 40.0, 1});
        results->addSubview(line);
        scroll = std::make_shared<ScrollView>();
        scroll->setShowsHorizontalScrollIndicator(false);
        results->addSubview(scroll);
    }

    // ---- Content ----

    void rebuild() {
        static const std::vector<os_services::HyprWindow> none;
        auto *hypr = context.services.hypr;
        auto next = launcherResults(query, hypr ? hypr->windows() : none, context.services.apps);
        // Hyprland reports much that changes nothing here
        if (next == entries && !next.empty()) return;
        entries = std::move(next);
        tops.clear();
        size_t titleCount = 0;
        double y = 0;
        for (size_t i = 0; i < entries.size(); ++i) {
            const Entry &entry = entries[i];
            if (i == 0 || entries[i - 1].kind != entry.kind) {
                if (titleCount == titles.size()) {
                    titles.push_back(makeLabel(11.5, FontWeight::Semibold, ink::muted()));
                    scroll->addSubview(titles.back());
                }
                auto &title = *titles[titleCount++];
                title.setText(sectionTitle(entry.kind));
                title.setFrame({10, y + 4, 300, kTitleHeight - 4});
                title.setHidden(false);
                y += kTitleHeight;
            }
            showRow(i, y);
            tops.push_back(y);
            y += kRowHeight;
        }
        for (size_t i = titleCount; i < titles.size(); ++i) titles[i]->setHidden(true);
        for (size_t i = entries.size(); i < rows.size(); ++i) rows[i]->tile()->setHidden(true);
        const double height = entries.empty() ? 0 : std::min(y, kSize.height - kFieldHeight - 1 - kPadding - 4);
        scroll->setFrame({kPadding, 5, kRowWidth, height});
        scroll->setContentSize({kRowWidth, y});
        selected = std::min(selected, entries.empty() ? 0 : entries.size() - 1);
        mark();
        resize(entries.empty() ? kFieldHeight : kFieldHeight + 5 + height + kPadding);
    }

    void showRow(size_t index, double y) {
        if (index == rows.size()) {
            rows.push_back(std::make_unique<ResultRow>(kRowWidth, kRowHeight));
            const auto &tile = rows.back()->tile();
            tile->onClick = [this, index](bool secondary) { activate(index, secondary); };
            tile->onHover = [this, index](std::optional<ipr::Point> point) {
                if (point && hover.moved(*point)) select(index, false);
            };
            scroll->addSubview(tile);
        }
        const Entry &entry = entries[index];
        ResultRow &row = *rows[index];
        row.tile()->setHidden(false);
        row.tile()->setFrame({0, y, kRowWidth, kRowHeight});
        row.setTexts(entry.title, entry.detail);
        if (entry.kind == Entry::Kind::Calculation) row.icon().showSymbol("equal", 14, ink::primary(), ink::hover());
        else if (entry.kind == Entry::Kind::Agent) row.icon().showSymbol("sparkles", 14, ink::white(), ink::accent());
        else if (entry.kind == Entry::Kind::Window && entry.icon.empty())
            row.icon().showSymbol("macwindow", 14, ink::primary(), ink::hover());
        else row.icon().show(icons.app(entry.icon, 28, surface->displayScale()), entry.title);
    }

    // The surface keeps its size; only the card on it grows and shrinks.
    void resize(double height) {
        surface->setInputRegion(std::vector<wl::Rect>{{0, 0, double(kSize.width), height}});
        if (height == cardHeight) return;
        cardHeight = height;
        const auto apply = [this] {
            glass->setFrame({0, 0, double(kSize.width), cardHeight});
            results->setFrame({0, kFieldHeight, double(kSize.width), cardHeight - kFieldHeight});
        };
        if (surface->host().isShown()) View::animateSpring(0.24, 0, 0, 0, {}, apply);
        else View::performWithoutAnimation(apply);
    }

    // ---- State ----

    void open() {
        ensureSurface();
        if (surface->isPresented()) return;
        query.clear();
        entries.clear();
        field->setText({});
        hover.reset();
        selected = 0;
        rebuild();
        if (auto *hypr = context.services.hypr) hypr->update();
        surface->present();
        field->becomeFirstResponder();
        surface->host().textInputStateDidChange();
    }

    void queryChanged() {
        if (!surface->isPresented() || query == field->displayText()) return;
        query = field->displayText();
        selected = 0;
        scroll->setContentOffset({0, 0});
        rebuild();
    }

    void mark() {
        for (size_t i = 0; i < rows.size(); ++i) {
            const bool on = i == selected && i < entries.size();
            rows[i]->tile()->setMarked(on);
            rows[i]->setHint(on ? hintFor(entries[i].kind) : "");
        }
    }

    void select(size_t index, bool scrolls = true) {
        if (index >= entries.size()) return;
        selected = index;
        mark();
        // With its section's title
        const double above = index == 0 || entries[index - 1].kind != entries[index].kind ? kTitleHeight : 0;
        if (scrolls) reveal(*scroll, {0, tops[index] - above, kRowWidth, kRowHeight + above});
    }

    bool handleKey(const wl::KeyInput &key) {
        if (!key.pressed || !surface->isPresented()) return false;
        if (key.modifiers & (wl::ModifierControl | wl::ModifierAlt | wl::ModifierLogo)) return false;
        const bool shift = key.modifiers & wl::ModifierShift;
        const auto move = [this](size_t delta) {
            if (!entries.empty()) select((selected + delta) % entries.size());
        };
        switch (key.keysym) {
            case XKB_KEY_Escape: surface->dismiss(); return true;
            case XKB_KEY_Down: move(1); return true;
            case XKB_KEY_Up: move(entries.size() - 1); return true;
            case XKB_KEY_Tab:
            case XKB_KEY_ISO_Left_Tab:
                move(shift || key.keysym == XKB_KEY_ISO_Left_Tab ? entries.size() - 1 : 1);
                return true;
            case XKB_KEY_Return:
            case XKB_KEY_KP_Enter:
                if (key.repeats) return true;
                queryChanged(); // the last syllable may not have been reported yet
                if (!entries.empty()) activate(shift ? entries.size() - 1 : selected, false);
                return true;
            default: return false;
        }
    }

    // ---- Actions ----

    void activate(size_t index, bool floating) {
        if (!surface->isPresented() || index >= entries.size()) return;
        const Entry entry = entries[index];
        auto *hypr = context.services.hypr;
        auto *apps = context.services.apps;
        switch (entry.kind) {
            case Entry::Kind::Calculation:
                ensureClipboard().processes.detach({"wl-copy", "--", entry.id});
                surface->dismiss();
                break;
            case Entry::Kind::Window:
                // Hyprland gives the focus back to the last window when the layer goes, so this comes after
                surface->dismiss([hypr, floating, address = entry.id] {
                    if (floating) hypr->summonFloating(address);
                    else hypr->focusWindow(address);
                });
                break;
            case Entry::Kind::App:
                surface->dismiss();
                if (const auto *app = apps ? apps->byId(entry.id) : nullptr)
                    apps->launch(*app, floating ? os_services::LaunchMode::Floating : os_services::LaunchMode::Default);
                break;
            case Entry::Kind::Agent:
                surface->dismiss();
                if (context.actions.openQuickAgent) context.actions.openQuickAgent(entry.id);
                break;
            case Entry::Kind::Task: break;
        }
    }
};

LauncherPanel::LauncherPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
LauncherPanel::~LauncherPanel() = default;

void LauncherPanel::open() {
    if (impl_) impl_->open();
}
void LauncherPanel::close() {
    if (impl_ && impl_->surface) impl_->surface->dismiss();
}
void LauncherPanel::toggle() { isVisible() ? close() : open(); }
void LauncherPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->appearanceOverride = lightMode;
    if (impl_->surface) impl_->surface->setAppearance(lightMode);
}
void LauncherPanel::setVisible(bool visible) { visible ? open() : close(); }
bool LauncherPanel::isVisible() const { return impl_ && impl_->surface && impl_->surface->isPresented(); }
void LauncherPanel::shutdown() { impl_.reset(); }
LinuxHost *LauncherPanel::host() const { return impl_ && impl_->surface ? &impl_->surface->host() : nullptr; }

} // namespace os_shell
