// The form a page is filled in with. It keeps the identity of every native control while the services report,
// so nothing that is being touched is ever replaced.
#pragma once

#include "Style.h"
#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/ProgressView/ProgressView.h"
#include "UiUi/Views/SegmentedControl/SegmentedControl.h"
#include "UiUi/Views/Slider/Slider.h"
#include "UiUi/Views/Switch/Switch.h"
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace settings {
using uiui::Label;
using uiui::TextAlignment;
using Action = std::function<void()>;

// Where the controls are, for tests.
struct Targets {
    void add(std::string name, const Node &view, std::optional<ipr::Point> point = {});
    // `find` knows where a view would be that is scrolled out of sight
    using Find = std::function<std::optional<ipr::Point>(const Node &view, ipr::Point point)>;
    void print(const Node &window, const Find &find = {}) const;
    void clear() { items.clear(); }

    struct Target {
        std::string name;
        std::weak_ptr<View> view;
        std::optional<ipr::Point> point;
    };
    std::vector<Target> items;
};

// A native button that answers the pointer in its own area only: no lift, no shadow, no scaling of the text.
class PressButton final : public uiui::Button {
    public:
    void setFills(Color rest, Color hover, Color press);
    // Text and symbol as given in every state; the reason why something cannot be pressed stands beside it.
    void setContent(const std::string &title, const Type &type, Color ink, Picture image = {}, double padding = 0,
                    double gap = 8, bool leading = false);

    private:
    std::optional<uiui::PointerStyle> pointerInteractionStyleForRegion(
        uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &) override;
    void pointerInteractionWillEnterRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                           uiui::PointerInteractionAnimator &) override;
    void pointerInteractionWillExitRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                          uiui::PointerInteractionAnimator &) override;
    void stateDidChange() override;
    void fill(double seconds);
    Color rest_ = Color::clear(), hover_ = Color::clear(), press_ = Color::clear();
    Color currentFill_ = Color::clear();
    bool hovered_ = false, fillsSet_ = false, fillApplied_ = false;
    bool configured_ = false;
    std::string title_;
    double fontSize_ = 0;
    FontWeight weight_ = FontWeight::Medium;
    Color ink_ = Color::clear();
    Picture image_;
    double padding_ = 0, gap_ = 0, cornerRadius_ = -1;
    bool leading_ = false;
};

void paintLabels(const Node &view, Color color); // every label in a control of the SDK
double textWidth(const std::string &value, const Type &type);

struct Choice {
    std::string label, value;
};

class Form {
    public:
    ~Form();
    void begin(const Theme &theme);
    // What was not placed again goes, unless a change of the rows is being put off: then it is still on the screen.
    void finish(bool keepRest = false);
    // Whether a control is being pressed or dragged
    bool isHeld() const;
    void stopIndicators();

    // Layout calls are in reading order. Every parent keeps its own controls, so a row that comes or goes never
    // takes those of another row with it. If a row changes type, just its own tail is rebuilt.
    template <class T = View> std::shared_ptr<T> place(const Node &parent, ipr::Rect frame) {
        auto &slot = slots_[parent];
        std::shared_ptr<T> view;
        bool created = false;
        const size_t index = slot.used;
        if (index < slot.nodes.size()) {
            auto &old = *slot.nodes[index];
            if (typeid(old) == typeid(T) && old.superview() == parent)
                view = std::static_pointer_cast<T>(slot.nodes[index]);
            else
                trim(slot);
        }
        if (!view) {
            view = std::make_shared<T>();
            parent->addSubview(view);
            slot.nodes.push_back(view);
            slot.frames.push_back(frame);
            slot.themes.push_back(-1);
            created = true;
        }
        ++slot.used;
        order_.push_back(view);
        if (created || slot.frames[index] != frame) {
            slot.frames[index] = frame;
            view->setFrame(frame);
        }
        return view;
    }

    std::shared_ptr<Label> text(const Node &parent, ipr::Point at, double width, const std::string &value,
                                const Type &type, Color color, TextAlignment alignment = TextAlignment::Left);
    // How tall a paragraph of this width will be
    static double heightOf(double width, const std::string &value, const Type &type);
    // As many lines as it takes. Returns the height.
    double paragraph(const Node &parent, ipr::Point at, double width, const std::string &value, const Type &type,
                     Color color);
    std::shared_ptr<uiui::ImageView> icon(const Node &parent, ipr::Point at, const Picture &picture, Color tint,
                                          double box = 20);

    // A grey capsule, set flush with `right`; `plain` leaves the grey away until the pointer is over it.
    std::shared_ptr<PressButton> button(const Node &parent, double right, double centerY, std::string name,
                                        const std::string &title, Action action, bool plain = false);
    // The same over a whole frame, and the one filled action
    std::shared_ptr<PressButton> grey(const Node &parent, ipr::Rect frame, std::string name, const std::string &title,
                                      Action action, Picture image = {});
    std::shared_ptr<PressButton> filled(const Node &parent, ipr::Rect frame, std::string name,
                                        const std::string &title, Action action);
    void toggle(const Node &parent, double right, double centerY, const std::string &name, bool on,
                std::function<void(bool)> change, bool enabled = true);
    void segments(const Node &parent, ipr::Rect frame, const std::string &name, const std::vector<Choice> &choices,
                  const std::string &value, std::function<void(const std::string &)> change, bool enabled = true);
    void slider(const Node &parent, ipr::Rect frame, const std::string &name, double fraction,
                std::function<void(double)> change, bool enabled = true, bool continuous = true,
                const char *low = nullptr, const char *high = nullptr);
    void progress(const Node &parent, ipr::Rect frame, double fraction);
    void busy(const Node &parent, ipr::Point center, bool active, bool large = false);

    // The keyboard's way through the controls, in reading order. `step` 0 lets go of them.
    // `reveal` brings the parent of the control into view before the ring is drawn around it.
    void moveFocus(int step, const std::function<void(const Node &parent)> &reveal = {});
    // Space and Return press it, Left and Right change its value. False when nothing has the focus.
    enum class Key { Press, Less, More };
    bool useFocus(Key key);

    Theme colors{false};
    Targets targets;

    private:
    std::shared_ptr<PressButton> press(const Node &parent, ipr::Rect frame, std::string name, const std::string &title,
                                       const Type &type, Action action, Picture image, Color ink, Color rest,
                                       Color hover, Color held);
    struct Slot {
        std::vector<Node> nodes;
        std::vector<ipr::Rect> frames;
        std::vector<int8_t> themes; // -1 unstyled, 0 light, 1 dark
        size_t used = 0; // in this pass
    };
    static void trim(Slot &slot);
    void drawFocus();
    std::vector<std::shared_ptr<uiui::Control>> stops() const;
    std::weak_ptr<uiui::Control> focus_;
    std::shared_ptr<uiui::ImageView> ring_;
    std::map<Node, Slot> slots_; // by parent, which stays alive as long as its controls
    std::vector<Node> order_;    // of this pass, in reading order
};
} // namespace settings
