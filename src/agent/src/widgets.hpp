// Ink, type and the few controls both agent panels are set with. Glass is painted by nobody here: what a
// panel adds to its sheet is text, symbols and the state of one row or button at a time.
#pragma once

#include "UiUi/Controllers/ViewController.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Views/ActivityIndicatorView/ActivityIndicatorView.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/ScrollView/ScrollView.h"
#include "UiUi/Views/TabBar/TabBar.h"
#include "UiUiLinux/LinuxTextField.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace os_shell::agent {

namespace ink {
uiui::Color adaptive(unsigned dark, unsigned light, float darkAlpha = 1, float lightAlpha = 1);
uiui::Color primary();
uiui::Color sub();
uiui::Color muted(); // the same as sub(): nothing here is fainter than that
uiui::Color point();
uiui::Color wait();
uiui::Color danger();
uiui::Color support(); // one physical pixel around a stroke, never a plate
uiui::Color solid();
uiui::Color onSolid();
uiui::Color divider();
uiui::Color hover();
uiui::Color press();
uiui::Color chosen(bool hovered, bool pressed);
// For a surface that cannot be glass. The panels paint none of it.
uiui::Color veil();
} // namespace ink

uiui::Font font(double size, uiui::FontWeight weight = uiui::FontWeight::Medium);
uiui::Font mono(double size, uiui::FontWeight weight = uiui::FontWeight::Regular);
std::shared_ptr<uiui::Label> makeLabel(uiui::Font face, uiui::Color color, std::string text = {});
std::shared_ptr<uiui::View> makeFill(uiui::Color color, double radius = 0);
std::shared_ptr<const uiui::Image> symbol(std::string_view name, double size = 18);
std::shared_ptr<uiui::LinuxTextField> makeField(double size);

using LabelPtr = std::shared_ptr<uiui::Label>;
using ViewPtr = std::shared_ptr<uiui::View>;
using Action = std::function<void()>;

template <class T> std::shared_ptr<T> place(const ViewPtr &parent, std::shared_ptr<T> child, ipr::Rect frame) {
    child->setFrame(frame);
    parent->addSubview(child);
    return child;
}

// Text over glass. The glyphs' own shape, grown by one physical pixel, stands behind them in the opposite
// tone, so that a stroke keeps its contrast where the backdrop is neither light nor dark.
class InkText final : public uiui::View {
    public:
    static std::shared_ptr<InkText> create(uiui::Font face, uiui::Color color, std::string text = {});

    void setText(std::string text);
    void setAttributedText(uiui::AttributedString text);
    void setFont(uiui::Font face);
    void setTextColor(uiui::Color color);
    void setTextAlignment(uiui::TextAlignment alignment);
    void setNumberOfLines(size_t lines);
    const std::string &text() const { return label_->text(); }

    ipr::Size sizeThatFits(ipr::Size size) const override { return label_->sizeThatFits(size); }
    double textWidth() const { return label_->sizeThatFits({0, 0}).width; }

    // Where the last line ends, in this view.
    struct Tail {
        double x = 0;
        double baseline = 0;
        bool truncated = false;
    };
    std::optional<Tail> tail() const;

    protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

    private:
    struct Set;
    std::optional<Set> compose(ipr::Size size) const;
    void invalidate();

    LabelPtr label_;
    std::shared_ptr<uiui::ImageView> halo_;
    ipr::Size drawn_;
    bool stale_ = true;
};
using TextPtr = std::shared_ptr<InkText>;

// A symbol in the middle of its box, with the same support as text.
class InkIcon final : public uiui::View {
    public:
    static std::shared_ptr<InkIcon> create(std::string_view name, double size, uiui::Color color);
    void setSymbol(std::string_view name);
    void setColor(uiui::Color color);
    void setSupported(bool supported);

    protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

    private:
    std::string name_;
    double size_ = 18;
    bool supported_ = true;
    bool stale_ = true;
    std::shared_ptr<const uiui::Image> image_;
    std::shared_ptr<uiui::ImageView> halo_, icon_;
};
using IconPtr = std::shared_ptr<InkIcon>;

// Tells its owner when a mouse is over it.
class Hover final : public uiui::PointerInteractionDelegate {
    public:
    using Changed = std::function<void(bool)>;
    static std::shared_ptr<Hover> install(uiui::View &view, Changed changed);
    void willEnterRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                         uiui::PointerInteractionAnimator &) override { changed_(true); }
    void willExitRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                        uiui::PointerInteractionAnimator &) override { changed_(false); }

    private:
    Changed changed_;
};

// Changes a wash of color under the pointer: 80 ms in, 110 out, at once under a finger.
void wash(const ViewPtr &view, uiui::Color color, bool entering, bool animated);

// A button without a plate. Its symbol, title and trailing symbol start `kInset` inside its frame.
class InkButton final : public uiui::Button {
    public:
    static constexpr double kInset = 8;

    struct Look {
        std::string title{};
        std::string icon{};
        std::string trailing{};
        uiui::Color color = ink::primary();
        double size = 14;
        double iconSize = 16;
        bool strong = false;
        bool solid = false;
        bool spread = false; // the title from the leading edge, the trailing symbol at the other one
        double titleX = 0;   // where the title starts if there is a symbol before it; 0 follows the symbol
    };

    static std::shared_ptr<InkButton> create(Look look, agent::Action action);
    void setLook(Look look);
    const Look &look() const { return look_; }
    double fittingWidth() const;
    // The state fills the whole frame with these corners, as in a row.
    void setPlate(double radius);

    protected:
    void layoutSubviews() override;
    void stateDidChange() override;

    private:
    void paint(bool animated);

    Look look_;
    double plate_ = 0;
    bool hovered_ = false;
    ViewPtr wash_;
    IconPtr icon_, trailing_;
    TextPtr title_;
    std::shared_ptr<Hover> hover_;
};
using ButtonPtr = std::shared_ptr<InkButton>;

void setBusy(const std::shared_ptr<uiui::ActivityIndicatorView> &indicator, bool running);

// A tab's symbol over its name, as the one template drawing TabBar asks for.
uiui::TabBarItem tabItem(std::string identifier, std::string_view symbolName, const std::string &title);

// A scroll view without a bar over it, clipped to its own frame.
void quiet(uiui::ScrollView &scroll);

} // namespace os_shell::agent
