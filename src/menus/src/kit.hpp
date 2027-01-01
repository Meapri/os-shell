// What the menus share: the ink on the glass, the one sheet of glass, and uiui's own controls in that ink.
#pragma once

#include "os_shell/shell_context.hpp"

#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/LiquidLens/LiquidLensView.h"
#include "UiUi/Views/ProgressView/ProgressView.h"
#include "UiUi/Views/ScrollView/ScrollView.h"
#include "UiUi/Views/SegmentedControl/SegmentedControl.h"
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

// Greyscale, by the tone of what is behind the glass. One object per color: views compare dynamic colors by identity.
namespace tone {
const uiui::Color &ink();   // everything written, and every symbol
const uiui::Color &sub();   // second lines
const uiui::Color &part();  // what a switch, a slider or a progress bar has filled
const uiui::Color &fill();  // buttons, fields and what is chosen
const uiui::Color &over();  // the same under the pointer
const uiui::Color &solid(); // the one button that decides
const uiui::Color &paper(); // what is written on that
const uiui::Color &clear();
} // namespace tone

// From a panel to the bar, to the screen's edges and to the next piece of glass
inline constexpr int kMargin = 8;
inline constexpr double kPanelRadius = 26;

// ---- Images ----

std::shared_ptr<const uiui::Image> imageFromRgba(const os_services::RgbaImage &image, double scale);
std::shared_ptr<const uiui::Image> symbol(
    std::string_view name, double points, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium,
    double scale = 0
);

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

template <class V> std::shared_ptr<V> put(uiui::View &parent, std::shared_ptr<V> view, ipr::Rect frame) {
    view->setFrame(frame);
    parent.addSubview(view);
    return view;
}

// One untinted sheet of Regular glass, which the compositor draws. `body` is where everything goes that lies on it:
// plain ink, since uiui has no backdrop here to be vibrant with.
struct Glass {
    std::shared_ptr<uiui::VisualEffectView> sheet;
    std::shared_ptr<uiui::View> body;
    void setFrame(ipr::Rect frame) const;
};
Glass makeGlass(double radius = kPanelRadius);

std::shared_ptr<uiui::Label> makeLabel(
    double points, uiui::FontWeight weight, const uiui::Color &color = tone::ink(),
    uiui::TextAlignment alignment = uiui::TextAlignment::Natural
);

// A symbol in the middle of its frame, as sharp as the screen
class SymbolView final : public uiui::ImageView {
public:
    static std::shared_ptr<SymbolView> create(
        std::string_view name = {}, double points = 16, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium
    );
    void show(std::string_view name);

protected:
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    void compose();
    std::string name_;
    double points_ = 16;
    uiui::ImageSymbolWeight weight_ = uiui::ImageSymbolWeight::Medium;
};

// uiui's button in the three looks of a panel: plain, on the white fill, and the solid one
class PanelButton final : public uiui::Button {
public:
    enum class Look { Plain, Fill, Solid };
    struct Style {
        std::string title;
        std::string symbol;
        double height = 28;
        double points = 12.5, symbolPoints = 13;
        Look look = Look::Fill;
        double inset = 12; // of a title
        bool leading = false; // the symbol and the title begin at the left
    };
    static std::shared_ptr<PanelButton> create(Style style, std::function<void()> action = {});
    static std::shared_ptr<PanelButton> round(
        std::string_view symbol, double size, double points, std::function<void()> action, Look look = Look::Fill
    );

    void setAction(std::function<void()> action);
    using Button::setAction;
    void setTitle(std::string title);
    using Button::setTitle;
    void setSymbol(std::string_view name);
    void setLook(Look look);
    // Where the keyboard is
    void setFocused(bool focused);
    // Forgets a pointer that went away with the surface
    void settle();
    double fittingWidth() const { return std::ceil(sizeThatFits({1000, style_.height}).width); }

    std::function<void(bool inside)> onHover;

    std::optional<uiui::PointerStyle> pointerInteractionStyleForRegion(
        uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &
    ) override;
    void pointerInteractionWillEnterRegion(
        uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &, uiui::PointerInteractionAnimator &
    ) override;
    void pointerInteractionWillExitRegion(
        uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &, uiui::PointerInteractionAnimator &
    ) override;
    // A title wider than its button ends in it
    ipr::Rect titleRectForContentRect(ipr::Rect content) const override;

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    void update();
    Style style_;
    std::shared_ptr<const uiui::Image> image_;
    std::shared_ptr<SymbolView> glyph_; // of a leading title
    bool hovered_ = false, focused_ = false;
};

// The white pill behind what is chosen: uiui's lens at rest
std::shared_ptr<uiui::LiquidLensView> makePill();
void placePill(uiui::LiquidLensView &pill, ipr::Rect frame);

// uiui's segmented control with its titles in the panels' ink and its lens in their white
class PanelSegments final : public uiui::SegmentedControl {
public:
    static std::shared_ptr<PanelSegments> create();
    void pointerInteractionWillEnterRegion(
        uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &, uiui::PointerInteractionAnimator &
    ) override;

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    void dress(uiui::View &view);
    bool dressed_ = false;
};

std::shared_ptr<uiui::ProgressView> makeProgress();

// 34 tall and round
std::shared_ptr<uiui::LinuxTextField> makeField(const std::string &placeholder);
// Its magnifying glass, for a screen of that scale
void setFieldSymbol(uiui::LinuxTextField &field, double scale);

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
// The faint shadow that tells a white fill from white glass
void lift(uiui::View &view);
double textWidth(const uiui::Label &label);
ipr::Rect frameOf(const uiui::View &view);
double scaleOf(const uiui::View &view);
void reveal(uiui::ScrollView &scroll, ipr::Rect rect);
// Out of where it is now, so a change of mind has no jump
void ease(double seconds, const std::function<void()> &change, std::function<void(bool)> done = {});

} // namespace os_shell::menus
