// What the pages are made of: grouped cards with rows, in the colors of iOS and macOS settings.
#pragma once

#include "UiUi/Colors/Color.h"
#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Images/Image.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/SegmentedControl/SegmentedControl.h"
#include "UiUi/Views/Slider/Slider.h"
#include "UiUi/Views/Switch/Switch.h"
#include "UiUi/Views/View/View.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Neutral grays only; color is for what is on, chosen or wrong.
namespace theme {
const uiui::Color &window();
const uiui::Color &sidebar();
const uiui::Color &card();
const uiui::Color &hairline();
const uiui::Color &fill();
const uiui::Color &fillHover();
const uiui::Color &ink();
const uiui::Color &inkSecondary();
const uiui::Color &inkMuted();
const uiui::Color &accent();
const uiui::Color &green();
const uiui::Color &amber();
const uiui::Color &red();
} // namespace theme

// Text is sharp only where it starts on a pixel, which whole points do not promise at 1.5x. Every frame
// goes through these; the root view sets the scale before it lays out.
void setPixelScale(double scale);
double snapped(double value);
ipr::Rect snapped(ipr::Rect frame);
double hairlineWidth();

std::shared_ptr<const uiui::Image>
symbol(const char *name, double size, uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);
std::shared_ptr<uiui::Label>
makeLabel(const std::string &text, double size, uiui::FontWeight weight, const uiui::Color &color);

// Whether the pointer is over a view. Costs nothing while it rests.
class HoverTracker final : public std::enable_shared_from_this<HoverTracker> {
    public:
    static std::shared_ptr<HoverTracker> attach(uiui::View &view, std::function<void(bool)> changed);

    private:
    void handle(uiui::HoverGestureRecognizer &recognizer);
    std::function<void(bool)> changed_;
};

// A capsule with a title, and a symbol when it has one.
class PillButton final : public uiui::Button {
    public:
    enum class Style { Plain, Prominent, Destructive };

    static std::shared_ptr<PillButton>
    create(const std::string &title, std::function<void()> action, Style style = Style::Plain, const char *symbolName = nullptr);
    void setText(const std::string &title);
    void setStyle(Style style);
    ipr::Size fittedSize() const;

    protected:
    void stateDidChange() override;

    private:
    void updateColors();
    Style style_ = Style::Plain;
    std::string title_;
    double symbolWidth_ = 0;
    bool hovered_ = false;
    std::shared_ptr<HoverTracker> hover_;
};

// A colored dot and a word.
class Badge final : public uiui::View {
    public:
    enum class Tone { Neutral, Good, Bad };
    static std::shared_ptr<Badge> create();
    void set(const std::string &text, Tone tone);
    ipr::Size fittedSize() const;

    protected:
    void layoutSubviews() override;

    private:
    std::shared_ptr<uiui::View> dot_;
    std::shared_ptr<uiui::Label> label_;
    Tone tone_ = Tone::Neutral;
    bool initialized_ = false;
};

// ---- Rows ----

class Row : public uiui::View {
    public:
    virtual double heightFor(double width) const = 0;
    // Where the hairline above the next row starts
    virtual double separatorInset() const { return 16; }
    // For the tests' `controls` command: what can be clicked, and where in this row
    struct Target {
        std::string name;
        ipr::Point point;
    };
    virtual std::vector<Target> targets() const { return {}; }
};

// To be called after a selection. It crossfades the titles to their new weight, and UiUi's Vulkan renderer cannot
// draw a mixed image: the titles would be gone for as long as it takes. A change without duration takes the
// crossfade's place, and the lens goes on moving.
void showTitlesAtOnce(uiui::SegmentedControl &control);

// Title and explanation on the left, one control on the right.
class SettingRow : public Row {
    public:
    static std::shared_ptr<SettingRow> create(const std::string &title, const std::string &hint = {});

    void setTitle(const std::string &title) {
        if (title_->text() != title) title_->setText(title);
    }
    void setHint(const std::string &hint);
    void setHintColor(const uiui::Color &color) { hint_->setTextColor(color); }
    void setIcon(const char *symbolName, const uiui::Color &color);
    // `fits` is asked at every layout; without it the size stays
    void setTrailing(std::shared_ptr<uiui::View> view, ipr::Size size);
    void setTrailing(std::shared_ptr<uiui::View> view, std::function<ipr::Size()> fits);
    // Grays out the row, and its control stops answering
    void setRowEnabled(bool enabled);

    // With a control made for it
    std::shared_ptr<uiui::Switch> addSwitch(std::function<void(bool)> action);
    std::shared_ptr<uiui::SegmentedControl>
    addSegments(std::vector<std::string> titles, double width, std::function<void(size_t)> action);
    std::shared_ptr<uiui::Label> addValue();
    std::shared_ptr<PillButton> addButton(std::shared_ptr<PillButton> button);

    double heightFor(double width) const override;
    double separatorInset() const override { return icon_ ? 46 : 16; }
    std::vector<Target> targets() const override;

    protected:
    void layoutSubviews() override;

    private:
    double textLeft() const { return icon_ ? 46 : 16; }
    double textWidth(double width, double trailing) const;
    ipr::Size trailingSize(double width) const;

    std::shared_ptr<uiui::ImageView> icon_;
    std::string iconSymbol_;
    std::shared_ptr<uiui::Label> title_, hint_, value_;
    std::shared_ptr<uiui::View> trailing_;
    std::function<ipr::Size()> fits_;
    bool rowEnabled_ = true;
};

// A slider under its title, with its value at the right.
class SliderRow final : public Row {
    public:
    static std::shared_ptr<SliderRow>
    create(const std::string &title, const char *lowSymbol, const char *highSymbol, float minimum, float maximum);

    std::function<void(float)> onChange;
    std::function<std::string(float)> format;

    // Left alone while the user drags it
    void setValue(float value);
    void setRowEnabled(bool enabled);
    const std::shared_ptr<uiui::Slider> &slider() const { return slider_; }

    double heightFor(double) const override { return 78; }
    std::vector<Target> targets() const override;

    protected:
    void layoutSubviews() override;

    private:
    void showValue(float value);
    std::shared_ptr<uiui::Label> title_, value_;
    std::shared_ptr<uiui::Slider> slider_;
};

// Text over the whole width.
class TextRow final : public Row {
    public:
    static std::shared_ptr<TextRow> create(const std::string &text = {});
    void setText(const std::string &text) {
        if (label_->text() != text) label_->setText(text);
    }
    double heightFor(double width) const override;

    protected:
    void layoutSubviews() override;

    private:
    std::shared_ptr<uiui::Label> label_;
};

// Can be clicked anywhere: a Wi-Fi network.
class ActionRow final : public Row {
    public:
    static std::shared_ptr<ActionRow> create(
        const char *symbolName, const uiui::Color &symbolColor, const std::string &title, const std::string &detail,
        std::function<void()> action
    );
    double heightFor(double) const override { return 44; }
    double separatorInset() const override { return 46; }
    std::vector<Target> targets() const override;

    protected:
    void layoutSubviews() override;

    private:
    class Surface;
    std::shared_ptr<Surface> surface_;
    std::shared_ptr<uiui::ImageView> icon_;
    std::shared_ptr<uiui::Label> title_, detail_;
};

// One line of the audit log.
class LogRow final : public Row {
    public:
    static std::shared_ptr<LogRow>
    create(const std::string &time, const std::string &action, const std::string &detail, std::optional<bool> ok);
    double heightFor(double) const override { return 32; }

    protected:
    void layoutSubviews() override;

    private:
    std::shared_ptr<uiui::Label> time_, action_, detail_, result_;
};

// Buttons side by side, onto a second line when they do not fit.
class ButtonsRow final : public Row {
    public:
    static std::shared_ptr<ButtonsRow> create(std::vector<std::shared_ptr<PillButton>> buttons);
    double heightFor(double width) const override { return arrange(width, false); }
    std::vector<Target> targets() const override;

    protected:
    void layoutSubviews() override { arrange(bounds().size.width, true); }

    private:
    double arrange(double width, bool places) const;
    std::vector<std::shared_ptr<PillButton>> buttons_;
};

// ---- Cards and pages ----

class Card final : public uiui::View {
    public:
    static std::shared_ptr<Card> create();
    template <typename R> std::shared_ptr<R> add(std::shared_ptr<R> row) {
        insert(row);
        return row;
    }
    // Replaces every row after the first `keep`
    void replaceRows(size_t keep, std::vector<std::shared_ptr<Row>> rows);
    void setRowHidden(const std::shared_ptr<Row> &row, bool hidden);
    const std::vector<std::shared_ptr<Row>> &rows() const { return rows_; }
    double heightFor(double width) const;

    protected:
    void layoutSubviews() override;

    private:
    void insert(const std::shared_ptr<Row> &row);
    std::vector<std::shared_ptr<Row>> rows_;
    std::vector<std::shared_ptr<uiui::View>> lines_;
};

class Page final : public uiui::View {
    public:
    static std::shared_ptr<Page> create();

    // A heading over a card, and a note under it. Both may be empty.
    std::shared_ptr<Card> addCard(const std::string &heading, const std::string &note = {});
    // The note of the last card, to change later
    std::shared_ptr<uiui::Label> note() const { return groups_.back().note; }

    // Brings a part of the page up to date. Runs now, and with every refresh().
    void bind(std::function<void()> update);
    void refresh();

    double heightFor(double width) const;
    std::vector<Row::Target> targets(const std::shared_ptr<uiui::View> &root) const;

    protected:
    void layoutSubviews() override;

    private:
    struct Group {
        std::shared_ptr<uiui::Label> heading;
        std::shared_ptr<Card> card;
        std::shared_ptr<uiui::Label> note;
    };
    double arrange(double width, bool places) const;
    std::vector<Group> groups_;
    std::vector<std::function<void()>> updates_;
};
