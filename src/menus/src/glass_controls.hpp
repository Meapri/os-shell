// The controls on glass that all panels of src/menus share: cards, highlights, segments, faders and result rows.
#pragma once

#include "kit.hpp"
#include "model.hpp"

#include <initializer_list>

namespace os_shell::menus {

// ---- Cards ----

template <typename V> std::shared_ptr<V> add(uiui::View &parent, std::shared_ptr<V> view, ipr::Rect frame) {
    view->setFrame(frame);
    parent.addSubview(view);
    return view;
}
inline ipr::Rect toFrame(const uiui::wayland::Rect &rect) { return {rect.x, rect.y, rect.width, rect.height}; }
inline uiui::wayland::Rect toRect(const ipr::Rect &rect, double dx = 0, double dy = 0) {
    return {rect.origin.x + dx, rect.origin.y + dy, rect.size.width, rect.size.height};
}
// Leaves alone the transform a press may have put on the view
void place(uiui::View &view, const uiui::wayland::Rect &rect);

// A card of glass. What is on it lies in a body of its own: the glass resizes its content view by itself, a little
// later than its edge.
struct Sheet {
    std::shared_ptr<uiui::VisualEffectView> glass;
    std::shared_ptr<uiui::View> body;
};
Sheet makeSheet(uiui::View &root, const uiui::wayland::Rect &rect, double radius = corner::card);
void placeSheet(const Sheet &sheet, const uiui::wayland::Rect &rect);

// ---- Marks ----

// Where the keyboard and the pointer are: one plate per group of things
class FocusFrame final : public uiui::View {
public:
    static std::shared_ptr<FocusFrame> create(
        uiui::View &parent, double radius = corner::tile, const uiui::Color &color = ink::hover()
    );
    void showAt(const ipr::Rect &frame, bool animated);
    void leave();

private:
    ipr::Rect target_;
    bool shown_ = false;
};

// Digits as wide as each other, so that a number does not move while it counts
class Readout final : public uiui::View {
public:
    static std::shared_ptr<Readout> create(double points, uiui::FontWeight weight, const uiui::Color &color, bool alignsRight);
    void setText(const std::string &text);
    double textWidth() const { return width_; }

protected:
    void layoutSubviews() override;

private:
    double points_ = 0, digit_ = 0, width_ = 0;
    uiui::FontWeight weight_{};
    uiui::Color color_;
    bool alignsRight_ = false;
    std::string text_;
    std::vector<std::pair<std::shared_ptr<uiui::Label>, double>> parts_; // with their widths
    size_t used_ = 0;
};

// An app, and in a list when it had something to say, behind a word for what cannot wait
uiui::AttributedString notificationMeta(const os_services::Notification &notification, double points, bool withTime);

// ---- Controls ----

class Switch final : public uiui::Control {
public:
    static constexpr double kWidth = 40, kHeight = 24;
    static std::shared_ptr<Switch> create();
    void setOn(bool on, bool animated);
    std::function<void(bool)> onChange;
    void touchesEnded(const uiui::Touches &touches, const uiui::Event &event) override;

private:
    std::shared_ptr<uiui::View> thumb_;
    bool on_ = false;
};

// A few choices side by side in a pill. The chosen one lies on a pill of its own.
class Segments final : public uiui::View {
public:
    static constexpr double kHeight = 32;
    static std::shared_ptr<Segments> create(const std::vector<std::string> &titles, double width);
    void select(size_t index, bool animated);
    std::function<void(size_t)> onSelect;

private:
    ipr::Rect frameOf(size_t index) const;
    std::vector<std::shared_ptr<Tile>> tiles_;
    std::vector<std::shared_ptr<uiui::Label>> labels_;
    std::shared_ptr<uiui::View> plate_;
    double segment_ = 0;
    std::optional<size_t> selected_;
};

// Lush tactile full-capsule pill fader: pressing the track glides there; dragging follows the pointer.
class Fader final : public uiui::Control {
public:
    static std::shared_ptr<Fader> create(double width, double height);
    // `dimmed`: it has a value that does nothing right now
    void show(double value, bool available, bool dimmed, bool animated);
    double value() const { return value_; }

    double minimum = 0;
    std::function<void(double)> onChange;

protected:
    bool beginTracking(const std::shared_ptr<uiui::Touch> &touch, const uiui::Event &event) override;
    bool continueTracking(const std::shared_ptr<uiui::Touch> &touch, const uiui::Event &event) override;
    void endTracking(const std::shared_ptr<uiui::Touch> &touch, const uiui::Event &event) override;
    void cancelTracking(const uiui::Event *event) override;
    void stateDidChange() override;

private:
    void scrub(double value, bool animated);
    void arrange(bool animated);
    void setHeld(bool held);

    FaderScale scale_{};
    double width_ = 0, height_ = 0;
    std::shared_ptr<uiui::View> fill_, thumb_;
    double value_ = 0, grip_ = 0;
    bool dimmed_ = false;
};

// ---- Lists ----

// A result: an icon, a title, a detail beside it, and at the right what tells it from the others
class ResultRow final {
public:
    static constexpr double kHeight = 44;
    explicit ResultRow(double width);
    const std::shared_ptr<Tile> &tile() const { return tile_; }
    void show(const Entry &entry, const std::string &note, bool accentNote = false);
    IconView &icon() { return *icon_; }

private:
    double width_;
    std::shared_ptr<Tile> tile_;
    std::shared_ptr<IconView> icon_;
    std::shared_ptr<uiui::Label> title_, detail_, note_;
};

} // namespace os_shell::menus
