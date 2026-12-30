// What the bar and its detached menu are made of: untouched glass, ink that stays readable on it, and buttons.
#pragma once

#include "ui.hpp"

#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/ScrollView/ScrollView.h"

#include <map>
#include <optional>

namespace os_shell::bar {

namespace dock {

// `dark` and `light` name what lies behind the ink, not the theme.
uiui::Color tone(unsigned dark, unsigned light, float alpha = 1);
const uiui::Color &ink();
const uiui::Color &sub();
const uiui::Color &point();
const uiui::Color &danger();
const uiui::Color &support();
const uiui::Color &inkWash(float alpha);
const uiui::Color &pointWash(float alpha);
inline constexpr float kHover = .05f, kPress = .09f, kChosen = .07f, kChosenHover = .095f, kChosenPress = .12f;

// Glass and nothing else: no fill, no outline and no shadow over what the compositor refracts.
std::shared_ptr<uiui::VisualEffectView> crystal(double radius, uiui::GlassEffectStyle style);
std::shared_ptr<uiui::View> plate(const uiui::Color &fill, double radius);
uiui::Font face(double points, uiui::FontWeight weight);

// Glass can have any brightness below any stroke. One physical pixel of the opposite tone follows the glyphs'
// own coverage, so a stroke never touches the backdrop and disappears into it where it already has contrast.
class Glyph final : public uiui::View {
    public:
    static std::shared_ptr<Glyph> create(std::shared_ptr<const uiui::Image> image = {}, const uiui::Color &color = ink());
    void setImage(std::shared_ptr<const uiui::Image> image);
    void setColor(const uiui::Color &color);

    protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

    private:
    std::shared_ptr<uiui::ImageView> halo_, image_;
};

class Word final : public uiui::View {
    public:
    // `steady` centers every digit in the widest one's cell
    static std::shared_ptr<Word> create(double points, uiui::FontWeight weight, const uiui::Color &color = ink(),
                                        uiui::TextAlignment alignment = uiui::TextAlignment::Center, bool steady = false);
    void setText(const std::string &text);
    const std::string &text() const { return text_; }
    void setWeight(uiui::FontWeight weight);
    void setAlignment(uiui::TextAlignment alignment);
    void setColor(const uiui::Color &color);
    double width() const;

    protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

    private:
    void compose();
    std::shared_ptr<uiui::ImageView> halo_;
    std::shared_ptr<uiui::Label> label_;
    std::string text_;
    double points_ = 14;
    uiui::FontWeight weight_ = uiui::FontWeight::Medium;
    bool steady_ = false, stale_ = true;
    ipr::Size drawn_{};
};

// UiUi's tracking, activation and pointer interaction around content of our own. Only the content gives way to a press.
class ActionButton final : public uiui::Button {
    public:
    static std::shared_ptr<ActionButton> create();
    std::function<void(bool)> onHover, onPress;
    ui::Button mouseButton = ui::Button::Left;
    uiui::EdgeInsets reach{};

    void add(const std::shared_ptr<uiui::View> &view) const { content_->addSubview(view); }
    void seat(ipr::Rect frame, double radius) const; // where a state shows
    void paint(const uiui::Color &fill, double seconds = 0);

    void pointerInteractionWillEnterRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                           uiui::PointerInteractionAnimator &) override;
    void pointerInteractionWillExitRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                          uiui::PointerInteractionAnimator &) override;
    void touchesBegan(const uiui::Touches &touches, const uiui::Event &event) override;
    bool pointMostlyInside(ipr::Point point, const uiui::Event *event) const override;

    protected:
    void layoutSubviews() override;
    void stateDidChange() override;

    private:
    std::shared_ptr<uiui::View> fill_, content_;
    uiui::Color color_;
    bool down_ = false;
};

} // namespace dock

class MenuPopup {
    public:
    explicit MenuPopup(ShellContext &context);

    struct Request {
        std::string owner;
        std::string output;
        BarEdge edge = BarEdge::Bottom;
        RectD anchor;
        os_services::MenuItem root;
        std::string title, detail;
        std::shared_ptr<const uiui::Image> image;
        std::map<int, std::string> symbols;
        std::vector<int> closing;
        std::function<void(int)> onPick;
        std::function<void(int)> onLevel;
        std::function<void()> onClosed;
    };
    void open(Request request);
    void update(os_services::MenuItem root);
    void fill(int id, std::vector<os_services::MenuItem> children);
    void close(std::function<void()> after = {});
    void closeNow();
    void setAppearance(uiui::UserInterfaceStyle style) { overlay_.setAppearance(style); }
    bool isOpen() const { return overlay_.isOpen(); }
    const std::string &owner() const { return request_.owner; }
    ui::Overlay &overlay() { return overlay_; }
    const std::vector<MenuRow> &rows() const { return rows_; }
    RectD cardFrame() const { return frame_; }

    private:
    void build();
    void clearContent();
    void rebuild(bool preserve = false);
    void pick(size_t index);
    void goBack();
    void select(int index, bool keyboard = false);
    bool key(const uiui::wayland::KeyInput &event);
    void notifyClosed();
    std::shared_ptr<const uiui::Image> rowIcon(const MenuRow &row) const;
    bool destructive(const MenuRow &row) const;

    ShellContext &context_;
    ui::Later later_;
    ui::Overlay overlay_;
    std::shared_ptr<uiui::View> holder_, content_;
    std::shared_ptr<uiui::VisualEffectView> card_;
    std::shared_ptr<uiui::ScrollView> list_;
    std::shared_ptr<ui::OutlineView> ring_;
    Request request_;
    std::vector<MenuRow> rows_;
    std::vector<RectD> boxes_;
    std::vector<std::shared_ptr<dock::ActionButton>> buttons_;
    std::vector<int> path_;
    RectD frame_;
    int selected_ = -1;
    uint64_t revision_ = 0;
};

} // namespace os_shell::bar
