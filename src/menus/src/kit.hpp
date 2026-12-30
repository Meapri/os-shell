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

// ShellPalette's colors, following the view's light or dark appearance. Never a system label color: those
// turn vibrant on glass, and there is nothing behind them to be vibrant with.
namespace ink {
const uiui::Color &primary();
const uiui::Color &secondary();
const uiui::Color &muted();
const uiui::Color &subtle(); // surfaces
const uiui::Color &hover();
const uiui::Color &pressed();
const uiui::Color &hairline();
const uiui::Color &accent();
const uiui::Color &accentHover();
const uiui::Color &green();
const uiui::Color &amber();
const uiui::Color &red();
const uiui::Color &white();
const uiui::Color &clear();
} // namespace ink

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
// An untinted glass card, for the compositor to draw. Put views into its contentView(). Its style has to be the
// profile the host is given for it: Regular for menus and sheets, Clear for the small session menu.
std::shared_ptr<uiui::VisualEffectView> makeGlass(
    double radius, uiui::GlassEffectStyle style = uiui::GlassEffectStyle::Regular
);
// A field in the menus' ink
std::shared_ptr<uiui::LinuxTextField> makeField(const std::string &placeholder, double points, double inset);

// An app icon, or the first letter of the name on a soft square.
class IconView final : public uiui::View {
public:
    static std::shared_ptr<IconView> create();
    void show(std::shared_ptr<const uiui::Image> image, const std::string &name);
    void showSymbol(std::string_view name, double points, const uiui::Color &tint, const uiui::Color &background);

protected:
    void layoutSubviews() override;

private:
    std::shared_ptr<uiui::ImageView> image_;
    std::shared_ptr<uiui::Label> letter_;
    bool isSymbol_ = false;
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
    // A square button with one symbol
    static std::shared_ptr<Tile> button(std::string_view symbolName, double points, double side);

    void setColors(Colors colors);
    // The keyboard's place. It looks like hovering.
    void setMarked(bool marked);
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
    bool marked_ = false;
    bool wasHighlighted_ = false;
};

// An icon, a title and a detail on one line, with a hint at the end: a search result.
class ResultRow final {
public:
    ResultRow(double width, double height);
    const std::shared_ptr<Tile> &tile() const { return tile_; }
    void setTexts(const std::string &title, const std::string &detail);
    void setHint(const std::string &hint);
    IconView &icon() { return *icon_; }

private:
    void layout();
    double width_, height_;
    std::shared_ptr<Tile> tile_;
    std::shared_ptr<IconView> icon_;
    std::shared_ptr<uiui::Label> title_, detail_, hint_;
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

// Puts text at the top of `frame`, as tall as it needs to be up to the frame's height.
void placeTop(uiui::Label &label, ipr::Rect frame);
void setCorner(uiui::View &view, double radius);
void reveal(uiui::ScrollView &scroll, ipr::Rect rect);

} // namespace os_shell::menus
