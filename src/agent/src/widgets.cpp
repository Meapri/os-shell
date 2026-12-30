#include "widgets.hpp"

#include "os_shell/shell_context.hpp"

#include <algorithm>
#include <cmath>

namespace os_shell::agent {

using namespace uiui;

namespace ink {
namespace {
Color themed(Color (*color)(bool light)) {
    return Color::dynamic([color](const TraitCollection &traits) {
        return color(traits.userInterfaceStyle != UserInterfaceStyle::Dark);
    });
}
} // namespace

// Single instances: dynamic colors are equal only when they share their provider, and setting an equal color
// draws nothing.
#define OS_AGENT_INK(name, source)                                                                           \
    const Color &name() {                                                                                    \
        static const Color color = themed(&ShellPalette::source);                                            \
        return color;                                                                                        \
    }
OS_AGENT_INK(primary, inkPrimary)
OS_AGENT_INK(subtle, surfaceSubtle)
OS_AGENT_INK(hover, surfaceHover)
OS_AGENT_INK(hairline, hairline)
OS_AGENT_INK(accent, accent)
OS_AGENT_INK(green, green)
OS_AGENT_INK(amber, amber)
OS_AGENT_INK(red, red)
#undef OS_AGENT_INK
// These two are stronger than the palette's: see src/menus/src/kit.cpp.
const Color &secondary() {
    static const Color color = themed([](bool light) {
        return light ? ShellPalette::inkSecondary(true) : Color(0xec / 255.0f, 0xec / 255.0f, 0xef / 255.0f);
    });
    return color;
}
const Color &muted() {
    static const Color color = themed([](bool light) {
        return light ? Color(0x3f / 255.0f, 0x3f / 255.0f, 0x46 / 255.0f) : Color(0xd0 / 255.0f, 0xd0 / 255.0f, 0xd6 / 255.0f);
    });
    return color;
}
const Color &well() {
    static const Color color = themed([](bool light) { return light ? ShellPalette::surfaceSubtle(true) : Color(0, 0, 0, 0.16f); });
    return color;
}
const Color &veil() {
    static const Color color = themed([](bool light) {
        return light ? Color(1, 1, 1, 0.00f) : Color(0.04f, 0.04f, 0.05f, 0.15f);
    });
    return color;
}
} // namespace ink

namespace {
Color tinted(const Color &color) {
    return color.withAlphaComponent(0.16f);
}

const Color &redFill() {
    static const Color color = tinted(ink::red());
    return color;
}

const Color &redFillHover() {
    static const Color color = ink::red().withAlphaComponent(0.26f);
    return color;
}

const Color &accentHover() {
    static const Color color = ink::accent().withAlphaComponent(0.86f);
    return color;
}

const Color &onAccent() {
    static const Color color = Color::white();
    return color;
}
} // namespace

Font font(double size, FontWeight weight) {
    return Font::systemFont(size, weight);
}

Font monospacedFont(double size) {
    for (const char *name : {"JetBrainsMono-Regular", "NotoSansMono-Regular", "DejaVuSansMono"}) {
        if (auto found = Font::named(name, size)) {
            return *found;
        }
    }
    return font(size);
}

std::shared_ptr<const Image> symbol(const char *name, double size, ImageSymbolWeight weight) {
    return Image::systemNamed(name, ImageSymbolConfiguration::withPointSize(size, weight));
}

std::shared_ptr<Label> makeLabel(Font font, const Color &color, std::string text) {
    auto label = std::make_shared<Label>();
    label->setFont(std::move(font));
    label->setTextColor(color);
    label->setText(std::move(text));
    label->setUserInteractionEnabled(false);
    return label;
}

std::shared_ptr<View> makeFill(const Color &color, double radius) {
    auto view = std::make_shared<View>();
    view->setBackgroundColor(color);
    view->setUserInteractionEnabled(false);
    round(*view, radius);
    return view;
}

double textWidth(const Label &label) {
    // A point more, because snapping to pixels may take some of it away again.
    return std::ceil(label.intrinsicContentSize().width) + 1;
}

void place(View &view, ipr::Rect frame) {
    const double scale = std::max(1.0, view.traitCollection().displayScale);
    const auto snap = [scale](double value) { return std::round(value * scale) / scale; };
    const double left = snap(frame.origin.x);
    const double top = snap(frame.origin.y);
    view.setFrame(
        {left,
         top,
         snap(frame.origin.x + frame.size.width) - left,
         snap(frame.origin.y + frame.size.height) - top}
    );
}

void round(View &view, double radius) {
    view.layer()->setCornerRadius(radius);
    view.layer()->setCornerCurve(ipr::CornerCurve::Continuous);
}

// ---- HoverControl ----

void HoverControl::onTap(std::function<void()> handler) {
    addAction(
        [handler = std::move(handler)](const std::shared_ptr<Control> &) { handler(); },
        ControlEvent::TouchUpInside
    );
}

void HoverControl::trackHover() {
    auto recognizer = std::make_shared<HoverGestureRecognizer>();
    recognizer->addTarget(
        std::static_pointer_cast<HoverControl>(shared_from_this()), &HoverControl::hoverChanged
    );
    addGestureRecognizer(std::move(recognizer));
}

void HoverControl::hoverChanged(HoverGestureRecognizer &recognizer) {
    const auto state = recognizer.state();
    const bool hovered = state == GestureState::Began || state == GestureState::Changed;
    if (hovered != hovered_) {
        hovered_ = hovered;
        appearanceDidChange();
    }
}

// ---- Chip ----

namespace {
constexpr double kIconGap = 6;

double iconSize(double fontSize) {
    return fontSize + 0.5;
}
} // namespace

std::shared_ptr<Chip> Chip::create(Style style, std::string title, const char *symbolName) {
    auto chip = std::make_shared<Chip>();
    chip->style_ = style;
    chip->icon_ = std::make_shared<ImageView>();
    chip->icon_->setUserInteractionEnabled(false);
    chip->label_ = makeLabel(font(chip->fontSize_, FontWeight::Semibold), ink::primary(), std::move(title));
    chip->addSubview(chip->icon_);
    chip->addSubview(chip->label_);
    if (style == Style::Badge) {
        chip->setUserInteractionEnabled(false);
    } else {
        chip->trackHover();
    }
    chip->setSymbol(symbolName);
    chip->appearanceDidChange();
    return chip;
}

void Chip::setTitle(const std::string &title) {
    if (label_->text() != title) {
        label_->setText(title);
        setNeedsLayout();
    }
}

void Chip::setSymbol(const char *name) {
    if (symbolName_ != name) {
        symbolName_ = name;
        icon_->setImage(name ? symbol(name, iconSize(fontSize_), ImageSymbolWeight::Semibold) : nullptr);
        setNeedsLayout();
    }
}

void Chip::setSymbolColor(const Color &color) {
    symbolColor_ = color;
    appearanceDidChange();
}

void Chip::setFontSize(double size) {
    fontSize_ = size;
    label_->setFont(font(size, FontWeight::Semibold));
    if (const char *name = std::exchange(symbolName_, nullptr)) {
        setSymbol(name);
    }
    setNeedsLayout();
}

void Chip::setLeadingAligned(bool leading) {
    leading_ = leading;
    setNeedsLayout();
}

double Chip::fittingWidth() const {
    const double icon = symbolName_ ? std::ceil(icon_->sizeThatFits({}).width) : 0;
    const double text = label_->text().empty() ? 0 : textWidth(*label_);
    return icon + text + (icon > 0 && text > 0 ? kIconGap : 0) + (style_ == Style::Badge ? 18 : 24);
}

void Chip::layoutSubviews() {
    HoverControl::layoutSubviews();
    const auto size = bounds().size;
    round(*this, size.height / 2);
    const auto icon = symbolName_ ? icon_->sizeThatFits({}) : ipr::Size{};
    const double inset = style_ == Style::Badge ? 9 : 12;
    const double available = size.width - 2 * inset;
    const double gap = symbolName_ && !label_->text().empty() ? kIconGap : 0;
    const double text = label_->text().empty()
                            ? 0
                            : std::min(textWidth(*label_), std::max(0.0, available - icon.width - gap));
    double x = leading_ ? inset : (size.width - icon.width - gap - text) / 2;
    place(*icon_, {x, (size.height - icon.height) / 2, icon.width, icon.height});
    x += icon.width + gap;
    place(*label_, {x, 0, text, size.height});
}

void Chip::appearanceDidChange() {
    const bool pressed = isHighlighted();
    const bool lit = isHovered() || pressed;
    const Color *fill = &ink::subtle();
    const Color *title = &ink::primary();
    const Color *tint = &ink::secondary();
    switch (style_) {
        case Style::Subtle:
            fill = lit ? &ink::hover() : &ink::subtle();
            break;
        case Style::Ghost: {
            static const Color clear = Color::clear();
            fill = lit ? &ink::hover() : &clear;
            title = &ink::secondary();
            break;
        }
        case Style::Accent:
            fill = lit ? &accentHover() : &ink::accent();
            title = tint = &onAccent();
            break;
        case Style::Destructive:
            fill = lit ? &redFillHover() : &redFill();
            tint = &ink::red();
            break;
        case Style::Toggle:
            if (isSelected()) {
                fill = lit ? &accentHover() : &ink::accent();
                title = tint = &onAccent();
            } else {
                fill = lit ? &ink::hover() : &ink::subtle();
                title = &ink::secondary();
            }
            break;
        case Style::Badge:
            fill = &ink::well();
            break;
    }
    setBackgroundColor(*fill);
    label_->setTextColor(*title);
    icon_->setTintColor(symbolColor_ && title != &onAccent() ? *symbolColor_ : *tint);
    const double alpha = !isEnabled() ? 0.4 : pressed ? 0.7 : 1;
    label_->setAlpha(alpha);
    icon_->setAlpha(alpha);
}

// ---- StatusDot ----

std::shared_ptr<StatusDot> StatusDot::create() {
    auto dot = std::make_shared<StatusDot>();
    dot->setUserInteractionEnabled(false);
    dot->layer()->setCornerRadius(kSize / 2);
    dot->setBackgroundColor(ink::muted());
    return dot;
}

void StatusDot::setColor(const Color &color) {
    setBackgroundColor(color);
}

const Color &statusColor(const std::string &status) {
    if (status == "running") {
        return ink::accent();
    }
    if (status == "done") {
        return ink::green();
    }
    return status == "error" ? ink::red() : ink::muted();
}

} // namespace os_shell::agent
