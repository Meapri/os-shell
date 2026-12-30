// The few views the menus are made of.
#pragma once

#include "os_shell/shell_context.hpp"

#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Views/Control/Control.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/ScrollView/ScrollView.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "UiUiLinux/LinuxTextField.h"

#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace os_shell::menus {

// The palette of Lumen OS, following the view's light or dark appearance. Never a system label color: those turn
// vibrant on glass, and there is nothing behind them to be vibrant with. The lesser inks are a step stronger than in
// a window: glass lets a white page or a black terminal through, and small text keeps 4.5:1 on both.
namespace ink {
const uiui::Color &primary();
const uiui::Color &secondary();
const uiui::Color &muted();
const uiui::Color &subtle(); // surfaces
const uiui::Color &well();   // tonal wells inside a single glass sheet
const uiui::Color &wellHover();
const uiui::Color &wellPressed();
const uiui::Color &tileBadgeOff(); // circular icon badge when a tile is off
const uiui::Color &hover();
const uiui::Color &pressed();
const uiui::Color &raised(); // under what is chosen
const uiui::Color &hairline();
const uiui::Color &groove();     // what a fader runs in
const uiui::Color &cobalt();     // the one accent: what is on, how far a fader is
const uiui::Color &cobaltText(); // words
const uiui::Color &cobaltTint(); // behind what is on
const uiui::Color &cobaltHover();
const uiui::Color &cobaltPressed();
const uiui::Color &sliderFill(); // luminous pill slider fill (contrast-safe for overlaid text)
const uiui::Color &sliderDim();  // muted / inactive pill slider fill
const uiui::Color &emerald();    // healthy / charging
const uiui::Color &emeraldTint();
const uiui::Color &amber();   // at work
const uiui::Color &coral();   // destructive
const uiui::Color &coralText();
const uiui::Color &coralTint();
const uiui::Color &white();
const uiui::Color &clear();
} // namespace ink

// Soft, concentric squircles: what lies 8 inside a card of 26 has 18, what lies 10 inside has 16, and inner badges have 12
namespace corner {
inline constexpr double card = 26, inner = 18, tile = 16, chip = 12;
} // namespace corner

// Everything is measured in 4, 8, 12, 16 and 24. Every card starts with a column of icons and one of text, which stand
// in one line from card to card.
namespace space {
inline constexpr double pad = 8;               // from a card's edge to what lies in it, and between those
inline constexpr double inset = 16;            // to what is written on it
inline constexpr double icon = 24, text = 52;  // the icons' column begins at the inset
inline constexpr double button = 32;           // a round button with a symbol
} // namespace space

// How long things take, in seconds. Springs without a bounce start fast, land softly and can change their mind on the way.
// What the keyboard does all day (stepping through a list, searching, the launcher) does not move at all.
namespace motion {
inline constexpr double press = 0.12, quick = 0.15; // a tile under the finger; a tab, a chevron, the pointer's highlight
inline constexpr double layout = 0.22;              // cards that make room for one another
inline constexpr double toastIn = 0.26, toastOut = 0.18;
void run(double seconds, bool animated, const std::function<void()> &change);
} // namespace motion

// ---- Images ----

std::shared_ptr<const uiui::Image> imageFromRgba(const os_services::RgbaImage &image, double scale);
std::shared_ptr<const uiui::Image>
symbol(std::string_view name, double points, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);

// App icons as uiui images, LRU-capped so browsing all apps never bloats memory.
class IconCache {
public:
    static constexpr size_t kDefaultCapacity = 64;

    explicit IconCache(ShellContext &context, size_t maxEntries = kDefaultCapacity)
        : context_(context), maxEntries_(maxEntries) {}
    // Null when the app has no icon
    std::shared_ptr<const uiui::Image> app(const std::string &id, double points, double scale);
    // Drops every cached icon whose app id is not in `keepIds` (keeps pinned icons warm on close).
    void pruneExcept(const std::unordered_set<std::string> &keepIds);
    void clear() {
        images_.clear();
        order_.clear();
    }
    size_t size() const { return images_.size(); }
    size_t capacity() const { return maxEntries_; }

private:
    using Key = std::pair<std::string, int>;
    struct Entry {
        std::shared_ptr<const uiui::Image> image;
        std::list<Key>::iterator lru;
    };

    ShellContext &context_;
    size_t maxEntries_;
    std::list<Key> order_;
    std::map<Key, Entry> images_;
};

// ---- Views ----

std::shared_ptr<uiui::Label> makeLabel(
    double points, uiui::FontWeight weight, const uiui::Color &color,
    uiui::TextAlignment alignment = uiui::TextAlignment::Left
);
// Not for the pointer: it belongs to the tile below.
std::shared_ptr<uiui::View> makeFill(const uiui::Color &color, double radius = 0);
std::shared_ptr<uiui::ImageView> makeSymbol(const uiui::Color &tint);
// An untinted glass card, for the compositor to draw as the Sheet profile. Put views into its contentView().
std::shared_ptr<uiui::VisualEffectView> makeGlass(double radius);
// A field in the menus' ink
std::shared_ptr<uiui::LinuxTextField> makeField(const std::string &placeholder, double points, double inset);

// An app icon, or the first letter of the name on a soft square. A symbol lies on nothing.
class IconView final : public uiui::View {
public:
    static std::shared_ptr<IconView> create();
    void show(std::shared_ptr<const uiui::Image> image, const std::string &name);
    void showSymbol(std::string_view name, double points, const uiui::Color &tint);

protected:
    void layoutSubviews() override;

private:
    std::shared_ptr<uiui::ImageView> image_;
    std::shared_ptr<uiui::Label> letter_;
};

// Anything clickable: a rounded surface that answers to the pointer and to the keyboard's selection.
class Tile final : public uiui::Control {
public:
    struct Colors {
        uiui::Color rest = ink::clear();
        uiui::Color hover = ink::hover();
        uiui::Color pressed = ink::pressed();
    };

    static std::shared_ptr<Tile> create(double radius);
    static std::shared_ptr<Tile> create(double radius, Colors colors);
    // One symbol on a plate, which is there only under the pointer unless the button stands by itself
    static std::shared_ptr<Tile> button(std::string_view symbolName, double points, double radius = corner::inner);
    static std::shared_ptr<Tile> soft(std::string_view symbolName, double points);
    static Colors softColors() { return {ink::subtle(), ink::hover(), ink::pressed()}; }

    void setColors(Colors colors);
    bool isHovered() const { return hovered_; }
    void setSymbol(std::string_view name, double points, const uiui::Color &tint);
    void setTitle(const std::string &text, double points, uiui::FontWeight weight, const uiui::Color &color);
    double titleWidth() const;

    // `secondary` is the right button
    std::function<void(bool secondary)> onClick;
    // Entered or moved, in the window; nothing when the pointer left
    std::function<void(std::optional<ipr::Point>)> onHover;

    void touchesEnded(const uiui::Touches &touches, const uiui::Event &event) override;

protected:
    void stateDidChange() override;
    void layoutSubviews() override;

private:
    void hoverChanged();
    void secondaryClicked();
    void update();

    Colors colors_;
    std::shared_ptr<uiui::HoverGestureRecognizer> hoverRecognizer_;
    std::shared_ptr<uiui::ImageView> symbol_;
    std::shared_ptr<uiui::Label> title_;
    bool hovered_ = false;
    bool wasHighlighted_ = false;
};

// Tells a pointer that moved from content that moved under a still pointer, which must not take the
// selection away from the keyboard.
class HoverFilter {
public:
    void reset() { last_.reset(); }
    bool moved(ipr::Point point);

private:
    std::optional<ipr::Point> last_;
};

// Listeners of the services, disconnected together.
class Connections {
public:
    ~Connections() { clear(); }
    template <typename... Args>
    void on(os_services::Signal<Args...> &signal, typename os_services::Signal<Args...>::Handler handler) {
        const int id = signal.connect(std::move(handler));
        undo_.push_back([&signal, id] { signal.disconnect(id); });
    }
    void clear() {
        for (const auto &undo : undo_) undo();
        undo_.clear();
    }

private:
    std::vector<std::function<void()>> undo_;
};

void setCorner(uiui::View &view, double radius);
double textWidth(const uiui::Label &label);
void reveal(uiui::ScrollView &scroll, ipr::Rect rect, bool animated = false);

} // namespace os_shell::menus
