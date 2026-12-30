// What the panels draw on their glass follows what is behind it. The compositor is one in this process, and
// LinuxHost is told its tone as lumen-glass.so tells it; the views are the panels' own.
#include "Check.h"
#include "GlassCompositor.h"
#include "ShmOutput.h"

#include "UiUi/Application/Application.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "UiUiLinux/UiUiLinuxHost.h"

#include "agent/src/widgets.hpp"
#include "bar/src/ui.hpp"
#include "menus/src/kit.hpp"
#include "os_shell/core/ui_helpers.hpp"

#include <cstdio>
#include <memory>
#include <vector>

using namespace uiui;
using namespace uiui::wayland::testing;
using Style = UserInterfaceStyle;

namespace {
constexpr uint32_t kLight = LUMEN_GLASS_SURFACE_V1_TONE_LIGHT, kDark = LUMEN_GLASS_SURFACE_V1_TONE_DARK;

class Renderer final : public ipr::LayerRenderer {
    void rootLayerDidChange() override { requestRedraw(); }
    void layerDidChange(ipr::Layer &, ipr::LayerChange) override { requestRedraw(); }
    bool renderFrame() override { return true; }
};

class Output final : public wayland::LayerTreeOutput {
public:
    ipr::LayerRenderer &renderer() override { return renderer_; }
    bool attachWayland(wl_display *display, wl_surface *surface, int32_t width, int32_t height) override {
        return shm_.attachWayland(display, surface, width, height);
    }
    void resizeWayland(int32_t width, int32_t height) override { shm_.resizeWayland(width, height); }
    void detachWayland() override { shm_.detachWayland(); }
    bool isAttached() const override { return shm_.isAttached(); }
    void setRenderScale(double scale) override { shm_.setRenderScale(scale); }
    void setNeedsRedraw() override { shm_.setNeedsRedraw(); }
    bool needsRedraw() const override { return shm_.needsRedraw() || renderer_.needsRedraw(); }
    bool renderAndPresent() override {
        renderer_.renderIfNeeded();
        return shm_.renderAndPresent();
    }

private:
    Renderer renderer_;
    ShmOutput shm_{[](uint32_t *pixels, int32_t, int32_t, double) { *pixels = kNoGlass; }};
};

// One of each kind of view whose color is not UiUi's
struct Views {
    struct Fill {
        const char *name;
        std::shared_ptr<View> view;
    };
    std::vector<Fill> fills;
    std::vector<std::pair<const char *, std::shared_ptr<Label>>> labels;

    static std::shared_ptr<View> swatch(const Color &color) {
        auto v = std::make_shared<View>();
        v->setBackgroundColor(color);
        return v;
    }

    Views() {
        namespace bar = os_shell::bar::ui::color;
        namespace menu = os_shell::menus;
        namespace agent = os_shell::agent;
        namespace core = os_shell::core;
        fills = {
            {"core's pill fill", swatch(core::ink(core::tone::pill))},
            {"the bar's pill", os_shell::bar::ui::plate(12, bar::pill())},
            {"the bar's hover", os_shell::bar::ui::plate(12, bar::hover())},
            {"the menus' fill", swatch(menu::tone::fill())},
            {"the menus' part", swatch(menu::tone::part())},
            {"the agent's fill", swatch(agent::ink::fill())},
            {"the agent's part", swatch(agent::ink::part())},
        };
        labels = {
            {"core", core::makeLabel(13, FontWeight::Semibold, core::tone::ink)},
            {"core, secondary", core::makeLabel(13, FontWeight::Semibold, core::tone::sub)},
            {"bar", os_shell::bar::ui::label("a", 12, FontWeight::Medium, bar::ink())},
            {"menus", menu::makeLabel(13, FontWeight::Medium, menu::tone::ink())},
            {"menus, sub", menu::makeLabel(13, FontWeight::Medium, menu::tone::sub())},
            {"agent", agent::makeLabel(agent::font(13), agent::ink::primary(), "a")},
            {"agent, sub", agent::makeLabel(agent::font(13), agent::ink::sub(), "a")},
        };
    }

    void addTo(View &parent) const {
        for (const auto &fill : fills) parent.addSubview(fill.view);
        for (const auto &[name, view] : labels) parent.addSubview(view);
    }

    static double luminance(const ipr::Color &c) { return 0.2126 * c.red + 0.7152 * c.green + 0.0722 * c.blue; }

    void expect(Style style) const {
        const bool light = style == Style::Light;
        const auto check = [&](bool good, const char *what) {
            if (!good) std::fprintf(stderr, "%s is not %s\n", what, light ? "light" : "dark");
            CHECK(good);
        };
        TraitCollection wanted, other;
        wanted.userInterfaceStyle = style;
        other.userInterfaceStyle = light ? Style::Dark : Style::Light;
        for (const auto &fill : fills) {
            const auto shown = fill.view->layer()->backgroundColor();
            const auto &color = fill.view->backgroundColor();
            check(shown == color.components(wanted) && !(shown == color.components(other)), fill.name);
        }
        for (const auto &[name, label] : labels) {
            check(label->traitCollection().userInterfaceStyle == style, name);
            check((luminance(label->textColor().components(label->traitCollection())) < 0.5) == light, name);
        }
    }
};

void run(const std::function<void(LinuxHost &, Compositor &, const Views &, const std::function<void()> &)> &test) {
    Compositor compositor(Answer::Accept, 2);
    {
        const auto app = wayland::WaylandApp::connect();
        CHECK(app);
        const Views views;
        auto host = LinuxHost::createPanel(
            *app, {.nameSpace = "test", .output = {}, .size = {200, 100}, .margins = {}}, std::make_unique<Output>(), [&] {
                auto content = std::make_shared<View>();
                auto glass = os_shell::core::makeCompositorGlassCard(12);
                glass->setFrame({10, 10, 180, 80});
                content->addSubview(glass);
                views.addTo(*glass->content());
                auto controller = std::make_shared<ViewController>();
                controller->setView(content);
                return controller;
            }
        );
        const std::function<void()> settle = [&] {
            const double limit = wayland::monotonicSeconds() + 5;
            for (int quiet = 0; quiet < 4 && wayland::monotonicSeconds() < limit; ++quiet) {
                const auto updates = host->surface().stats().updates;
                app->roundtrip();
                app->loop().iterate(20ms);
                if (host->surface().stats().updates != updates) quiet = -1;
            }
            CHECK(wayland::monotonicSeconds() < limit);
        };
        host->setAdaptiveAppearance(true);
        test(*host, compositor, views, settle);
        host.reset();
        app->roundtrip();
    }
    compositor.stop();
}

// A white page behind a dark desktop's panel, and a black terminal behind a light one's
void acrossTheTheme(Style desktop) {
    run([desktop](LinuxHost &host, Compositor &compositor, const Views &views, const auto &settle) {
        const bool dark = desktop == Style::Dark;
        const Style opposite = dark ? Style::Light : Style::Dark;
        std::vector<Style> heard;
        host.setAppearance(desktop);
        host.setEffectiveAppearanceChangedHandler([&](Style style) {
            views.expect(style); // no color lags behind the handler
            heard.push_back(style);
        });
        host.show();
        settle();
        views.expect(desktop); // until the compositor tells, and with a compositor that never does

        compositor.sendTone(dark ? kLight : kDark, dark ? 990 : 10);
        settle();
        views.expect(opposite);
        CHECK(heard == std::vector{opposite});
        CHECK(compositor.activeInk() == (dark ? 2u : 1u)); // the glass with them

        // The desktop's theme changes: what is behind still decides
        host.setAppearance(opposite);
        host.setAppearance(desktop);
        views.expect(opposite);
        CHECK(heard.size() == 1);

        compositor.sendTone(dark ? kDark : kLight, dark ? 10 : 990);
        settle();
        views.expect(desktop);
        CHECK(heard.size() == 2);

        // Closed, it forgets
        compositor.sendTone(dark ? kLight : kDark, dark ? 990 : 10);
        settle();
        host.hide();
        views.expect(desktop);
        host.setEffectiveAppearanceChangedHandler({});
    });
}

// With a tone that agrees with the theme nothing at all is drawn
void withTheTheme() {
    run([](LinuxHost &host, Compositor &compositor, const Views &views, const auto &settle) {
        host.setAppearance(Style::Dark);
        host.show();
        settle();
        const auto presents = host.surface().stats().presents;
        compositor.sendTone(kDark, 40);
        settle();
        views.expect(Style::Dark);
        CHECK(host.surface().stats().presents == presents);
    });
}
} // namespace

int main() {
    acrossTheTheme(Style::Dark);
    acrossTheTheme(Style::Light);
    withTheTheme();
    std::puts("adaptive: ok");
}
