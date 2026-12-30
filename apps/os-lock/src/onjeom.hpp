// The colors, type and stroke support of the Onjeom design system, for the lock screen. Every value is sRGB;
// `light` says what lies below the ink, not what the ink is.
#pragma once

#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace os_lock {

using Role = uiui::Color (*)(bool light);

namespace onjeom {
inline uiui::Color hex(uint32_t rgb, float alpha = 1) {
    return {float(rgb >> 16 & 255) / 255, float(rgb >> 8 & 255) / 255, float(rgb & 255) / 255, alpha};
}
inline uiui::Color ink(bool light) { return hex(light ? 0x201b18 : 0xfff9f1); }
inline uiui::Color sub(bool light) { return hex(light ? 0x483c35 : 0xe9dbcd); }
inline uiui::Color point(bool light) { return hex(light ? 0x8d3c1c : 0xffc297); }
inline uiui::Color ok(bool light) { return hex(light ? 0x285740 : 0xb8dcc0); }
inline uiui::Color wait(bool light) { return hex(light ? 0x744a07 : 0xf5d08d); }
inline uiui::Color danger(bool light) { return hex(light ? 0x942e39 : 0xffbdbb); }
inline uiui::Color paper(bool light) { return hex(light ? 0xfcf7ee : 0x211e1a); }
inline uiui::Color support(bool light) { return hex(light ? 0xe6dccd : 0x413933); }
inline uiui::Color solid(bool light) { return hex(light ? 0xba4b21 : 0xffc297); }
inline uiui::Color onSolid(bool light) { return hex(light ? 0xffffff : 0x201b18); }
inline uiui::Color hover(bool light) { return hex(light ? 0x201b18 : 0xfff9f1, .05f); }
inline uiui::Color press(bool light) { return hex(light ? 0x201b18 : 0xfff9f1, .09f); }
} // namespace onjeom

// The role in whatever appearance the view has. It never becomes vibrant.
uiui::Color tone(Role role);

struct Type {
    double size, line;
    uiui::FontWeight weight;
};
namespace type {
inline constexpr Type meta{13, 18, uiui::FontWeight::Medium};
inline constexpr Type label{14, 20, uiui::FontWeight::Medium};
inline constexpr Type strong{14, 20, uiui::FontWeight::Semibold};
inline constexpr Type control{15, 22, uiui::FontWeight::Medium};
inline constexpr Type name{16, 24, uiui::FontWeight::Semibold};
inline constexpr Type group{18, 26, uiui::FontWeight::Semibold};
inline constexpr Type title{24, 32, uiui::FontWeight::Semibold};
inline constexpr Type clock{96, 120, uiui::FontWeight::Medium};
} // namespace type

// Pretendard under its PostScript name, or the system's font in that weight
uiui::Font typeface(double size, uiui::FontWeight weight);
inline uiui::Font typeface(const Type &type) { return typeface(type.size, type.weight); }

// How far into a line of text its first and last ink lie, in points
struct InkExtent {
    double left = 0, right = 0, top = 0, bottom = 0;
};
InkExtent inkExtent(const std::string &text, const Type &type, double scale);

// The same picture, one physical pixel wider and in one color: what carries thin ink over folds and refracted
// edges. `picture` may be null.
std::shared_ptr<const uiui::Image> strokeSupport(const std::shared_ptr<const ipr::ImageSource> &picture, double scale,
                                                 uiui::Color color);

// A line or two of text set in one of the roles above, starting with its ink, not its bearing, at the left edge.
// With support its strokes are carried by the opposite tone; without, nothing is drawn but the text.
class Caption final : public uiui::View {
public:
    Caption(const Type &type, Role role, bool supported = false);
    void assemble();

    void setText(std::string text);
    void setRole(Role role);
    void setNumberOfLines(size_t lines) { label_->setNumberOfLines(lines); }
    void setTextAlignment(uiui::TextAlignment alignment) { label_->setTextAlignment(alignment); }
    const std::string &text() const { return label_->text(); }
    double width() const { return label_->intrinsicContentSize().width; }
    double heightFor(double width) const;
    const std::shared_ptr<uiui::Label> &label() const { return label_; }

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    const Type type_;
    const bool supported_;
    std::shared_ptr<uiui::ImageView> support_;
    std::shared_ptr<uiui::Label> label_ = std::make_shared<uiui::Label>();
    std::shared_ptr<const void> carried_; // the picture the support was made from
    std::string measured_;
    double bearing_ = 0, bearingScale_ = 0;
};

// A symbol in one role, with the same support
class Glyph final : public uiui::View {
public:
    Glyph(std::string_view name, double size, Role role, bool supported = false,
          uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);
    void assemble();
    void setSymbol(std::string_view name);
    void setRole(Role role);

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    std::string name_;
    double size_;
    Role role_;
    uiui::ImageSymbolWeight weight_;
    std::shared_ptr<uiui::ImageView> support_, picture_ = std::make_shared<uiui::ImageView>();
    double supportedScale_ = 0;
    bool supportedLight_ = false;
};

std::shared_ptr<const uiui::Image> symbol(std::string_view name, double size,
                                         uiui::ImageSymbolWeight weight = uiui::ImageSymbolWeight::Medium);

} // namespace os_lock
