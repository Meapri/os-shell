#include "os_shell/menus/session_menu_panel.hpp"

#include "kit.hpp"
#include "panel_surface.hpp"

#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/LiquidLens/LiquidLensView.h"
#include "UiUi/Views/NavigationBar/NavigationBar.h"
#include "UiUi/VisualEffects/GlassEffect.h"

#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <optional>

namespace os_shell {
namespace {
namespace wl = uiui::wayland;
using uiui::Color;
using uiui::Font;
using uiui::View;

// ---- Ink ----

Color ink(unsigned light, unsigned dark, float alpha = 1) {
    return Color::dynamic([=](const uiui::TraitCollection &traits) {
        const unsigned v = traits.userInterfaceStyle == uiui::UserInterfaceStyle::Dark ? dark : light;
        return Color((v >> 16) / 255.f, ((v >> 8) & 255) / 255.f, (v & 255) / 255.f, alpha);
    });
}

// The real face by its PostScript name: the system font's Regular and Medium can be one and the same here.
Font face(const char *name, uiui::FontWeight weight, double points) {
    return Font::named(name, points).value_or(Font::systemFont(points, weight));
}
Font medium(double points) { return face("Pretendard-Medium", uiui::FontWeight::Medium, points); }
Font semibold(double points) { return face("Pretendard-SemiBold", uiui::FontWeight::Semibold, points); }

// Premultiplied BGRA8 pixels, as IPR takes them.
class Pixels final : public ipr::ImageSource {
public:
    Pixels(size_t width, size_t height, std::vector<uint8_t> bytes)
        : width_(width), height_(height), bytes_(std::move(bytes)) {}
    ipr::Size pixelSize() const override { return {double(width_), double(height_)}; }
    bool rasterize(size_t width, size_t height, ipr::Size size, std::vector<uint8_t> &pixels) const override {
        if (size != pixelSize() || width < width_ || height < height_) return false;
        pixels.assign(width * height * 4, 0);
        for (size_t row = 0; row < height_; ++row)
            std::copy_n(bytes_.data() + row * width_ * 4, width_ * 4, pixels.data() + row * width * 4);
        return true;
    }

private:
    size_t width_, height_;
    std::vector<uint8_t> bytes_;
};

// Glass promises no luminance under a letter, so every stroke carries its own: one physical pixel of the opposite
// tone, cut from the very glyphs it surrounds, and nothing wider. `pad` pixels of room are added on every side.
std::shared_ptr<const uiui::Image> backed(const ipr::ImageSource &source, double scale, bool dark, size_t pad,
                                          bool keepsGlyphs = true) {
    const auto size = source.pixelSize();
    const size_t w = size_t(std::ceil(size.width)), h = size_t(std::ceil(size.height));
    std::vector<uint8_t> glyphs;
    if (!w || !h || !source.rasterize(w, h, size, glyphs)) return nullptr;
    const std::array<unsigned, 3> support = dark ? std::array{0x33u, 0x39u, 0x41u} : std::array{0xcdu, 0xdcu, 0xe6u};
    const size_t width = w + 2 * pad, height = h + 2 * pad;
    std::vector<uint8_t> out(width * height * 4, 0);
    const auto alpha = [&](ptrdiff_t x, ptrdiff_t y) -> unsigned {
        return x < 0 || y < 0 || x >= ptrdiff_t(w) || y >= ptrdiff_t(h) ? 0u : glyphs[(size_t(y) * w + size_t(x)) * 4 + 3];
    };
    for (size_t row = 0; row < height; ++row) {
        for (size_t column = 0; column < width; ++column) {
            const ptrdiff_t x = ptrdiff_t(column) - ptrdiff_t(pad), y = ptrdiff_t(row) - ptrdiff_t(pad);
            const unsigned side = std::max({alpha(x - 1, y), alpha(x + 1, y), alpha(x, y - 1), alpha(x, y + 1)});
            const unsigned corner = std::max({alpha(x - 1, y - 1), alpha(x + 1, y - 1), alpha(x - 1, y + 1), alpha(x + 1, y + 1)});
            const unsigned own = alpha(x, y), under = std::max({own, side, corner * 7 / 10});
            if (!under) continue;
            const unsigned kept = keepsGlyphs ? own : 0, rest = under * (255 - kept) / 255;
            auto *pixel = out.data() + (row * width + column) * 4;
            for (size_t c = 0; c < 3; ++c) {
                const unsigned glyph = kept ? glyphs[(size_t(y) * w + size_t(x)) * 4 + c] : 0;
                pixel[c] = uint8_t(std::min(255u, glyph + support[c] * rest / 255));
            }
            pixel[3] = uint8_t(std::min(255u, kept + rest));
        }
    }
    return uiui::Image::fromSource(std::make_shared<Pixels>(width, height, std::move(out)), scale);
}

// Native text layout and drawing, with the backing composed into the same image: the two cannot drift apart, and
// nothing is drawn again until the text, its width, its scale or its appearance changes.
class InkLabel final : public uiui::Label {
public:
    // Room for the backing before the first glyph
    static constexpr double kPad = 2;

    // `lineHeight` sets a paragraph, 0 a single line that ends in an ellipsis.
    static std::shared_ptr<InkLabel> create(double lineHeight = 0) {
        auto label = std::make_shared<InkLabel>();
        label->setUserInteractionEnabled(false);
        label->paragraph_.firstLineHeadIndent = label->paragraph_.headIndent = kPad;
        label->paragraph_.lineBreakMode =
            lineHeight > 0 ? uiui::LineBreakMode::WordWrapping : uiui::LineBreakMode::TruncatingTail;
        label->paragraph_.minimumLineHeight = label->paragraph_.maximumLineHeight = lineHeight;
        label->setNumberOfLines(lineHeight > 0 ? 0 : 1);
        return label;
    }
    void show(uiui::AttributedString text, const Font &font, const Color &color) {
        uiui::AttributedString styled;
        for (const auto &run : text.runs()) {
            auto attributes = run.attributes;
            attributes.paragraphStyle = paragraph_;
            styled.append(run.text, attributes);
        }
        setFont(font);
        setTextColor(color);
        setAttributedText(std::move(styled));
    }
    // Where the glyphs begin, not the view
    void place(double x, double y, double width, double height) { setFrame({x - kPad, y, width + 2 * kPad, height}); }
    void placeEnding(double right, double y, double height) {
        const double width = sizeThatFits({1000, height}).width - kPad;
        place(right - width, y, width, height);
    }

protected:
    void layoutSubviews() override {
        Label::layoutSubviews();
        const auto drawn = std::dynamic_pointer_cast<ipr::ImageContent>(layer()->content());
        if (!drawn || drawn == backed_) return;
        const auto &traits = traitCollection();
        const double scale = traits.displayScale > 0 ? traits.displayScale : 1;
        const auto image = backed(*drawn->source(), scale, traits.userInterfaceStyle == uiui::UserInterfaceStyle::Dark, 0);
        if (!image) return;
        backed_ = image->makeContent();
        setLayerContents(backed_);
    }

private:
    uiui::ParagraphStyle paragraph_;
    std::shared_ptr<ipr::ImageContent> backed_;
};

// A system symbol under the same rule, in the middle of its frame.
class InkSymbol final : public uiui::ImageView {
public:
    static std::shared_ptr<InkSymbol> create(const char *name = "", double points = 20, const Color &color = Color::clear()) {
        auto view = std::make_shared<InkSymbol>();
        view->setUserInteractionEnabled(false);
        view->setContentGravity(ipr::ContentGravity::Center);
        view->show(name, points, color);
        return view;
    }
    void show(const char *name, double points, const Color &color) {
        if (name_ == name && points_ == points && color_ && *color_ == color) return;
        name_ = name;
        points_ = points;
        color_ = color;
        compose();
    }

protected:
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        ImageView::traitCollectionDidChange(previous);
        compose();
    }

private:
    void compose() {
        const auto &traits = traitCollection();
        const double scale = traits.displayScale > 0 ? traits.displayScale : 1;
        auto configuration = uiui::ImageSymbolConfiguration::withPointSize(points_, uiui::ImageSymbolWeight::Medium);
        configuration.displayScale = scale;
        auto symbol = name_.empty() ? nullptr : uiui::Image::systemNamed(name_, configuration);
        if (symbol) symbol = symbol->withTintColor(color_->resolvedColor(traits));
        setImage(symbol ? backed(*symbol->source(), symbol->scale(), traits.userInterfaceStyle == uiui::UserInterfaceStyle::Dark, 2)
                        : nullptr);
    }

    std::string name_;
    double points_ = 0;
    std::optional<Color> color_;
};

// Where the keyboard is: a line of 2, 2 outside of a row. Backed like every other stroke.
class FocusRing final : public uiui::ImageView {
public:
    void show(const Color &color) {
        if (color_ && *color_ == color) return;
        color_ = color;
        compose();
    }

protected:
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override {
        ImageView::traitCollectionDidChange(previous);
        compose();
    }

private:
    void compose() {
        const auto &traits = traitCollection();
        const double scale = traits.displayScale > 0 ? traits.displayScale : 1;
        const size_t w = size_t(std::lround(bounds().size.width * scale)), h = size_t(std::lround(bounds().size.height * scale));
        if (!color_ || w < h || !h) return;
        const auto color = color_->resolvedColor(traits).components();
        const std::array<float, 4> bgra{color.blue, color.green, color.red, 1};
        std::vector<uint8_t> bytes(w * h * 4);
        const double radius = h / 2.0, stroke = 2 * scale;
        for (size_t y = 0; y < h; ++y) {
            for (size_t x = 0; x < w; ++x) {
                const double along = std::clamp(x + .5, radius, w - radius);
                const double outside = std::hypot(x + .5 - along, y + .5 - radius) - (radius - 1);
                const double cover = std::clamp(.5 - outside, 0., 1.) * std::clamp(outside + stroke + .5, 0., 1.);
                for (size_t c = 0; c < 4; ++c) bytes[(y * w + x) * 4 + c] = uint8_t(std::lround(bgra[c] * cover * 255));
            }
        }
        setImage(backed(Pixels(w, h, std::move(bytes)), scale, traits.userInterfaceStyle == uiui::UserInterfaceStyle::Dark, 0));
    }

    std::optional<Color> color_;
};

const auto primary = ink(0x201b18, 0xfff9f1);
const auto secondary = ink(0x483c35, 0xe9dbcd);
const auto danger = ink(0x942e39, 0xffbdbb);
const auto point = ink(0x8d3c1c, 0xffc297);
// One state of a row at a time: chosen, chosen under the pointer, held down
const std::array<Color, 3> chosen{ink(0x8d3c1c, 0xffc297, .070f), ink(0x8d3c1c, 0xffc297, .095f), ink(0x8d3c1c, 0xffc297, .120f)};
const std::array<Color, 3> armedFill{ink(0x942e39, 0xffbdbb, .095f), ink(0x942e39, 0xffbdbb, .095f), ink(0x942e39, 0xffbdbb, .140f)};
const std::array<Color, 3> quiet{Color::clear(), ink(0x201b18, 0xfff9f1, .050f), ink(0x201b18, 0xfff9f1, .090f)};

// ---- Measures ----

constexpr int kWidth = 328, kHeight = 356;
constexpr double kEdge = 24, kText = 56, kEnd = kWidth - kEdge;
constexpr double kBarTop = 8, kBar = 54, kFirstRow = 72, kRow = 48, kGroupGap = 20;
constexpr double kLensInset = 12;

using System = os_services::SystemControlService;
struct Choice {
    const char *title;
    const char *symbol;
    xkb_keysym_t key;
    void (System::*perform)();
    // Set for what ends the session, and asks for the same choice again
    const char *question, *outcome, *failure;
};

constexpr std::array<Choice, 5> choices{{
    {"잠그기", "lock.fill", XKB_KEY_l, &System::lockScreen, nullptr, nullptr, nullptr},
    {"절전", "moon.fill", XKB_KEY_s, &System::suspend, nullptr, nullptr, "절전으로 들어가지 못했습니다"},
    {"로그아웃", "rectangle.portrait.and.arrow.right", XKB_KEY_o, &System::logOut, "로그아웃할까요?",
     "열려 있는 작업을 마치고 로그아웃합니다.\n저장하지 않은 내용은 사라집니다.", nullptr},
    {"다시 시작", "arrow.clockwise", XKB_KEY_r, &System::reboot, "다시 시작할까요?",
     "열려 있는 작업을 마치고 다시 시작합니다.\n저장하지 않은 내용은 사라집니다.", "다시 시작하지 못했습니다"},
    {"전원 끄기", "power", XKB_KEY_p, &System::powerOff, "전원을 끌까요?",
     "열려 있는 작업을 마치고 전원을 끕니다.\n저장하지 않은 내용은 사라집니다.", "전원을 끄지 못했습니다"},
}};
constexpr size_t kCancel = choices.size();

double rowTop(size_t index) { return kFirstRow + kRow * double(index) + (index > 1 ? kGroupGap : 0); }
// Next to the action, in one of the two places its neighbours leave
double cancelTop(size_t armed) { return rowTop(armed == 2 ? 3 : armed - 1); }

// A row: a symbol at 24, a word at 56. The native button tracks the click and the pointer.
class RowButton final : public uiui::Button {
public:
    std::function<void(bool inside)> hovered;
    std::function<void()> pressChanged;

    static std::shared_ptr<RowButton> create() {
        auto button = std::make_shared<RowButton>();
        button->addSubview(button->symbol_);
        button->addSubview(button->title_);
        button->addSubview(button->hint_);
        button->symbol_->setFrame({kEdge - kLensInset - 2, kRow / 2 - 12, 24, 24});
        button->pointerInteraction()->setPausesPointerUpdatesWhilePanning(false);
        button->setPointerInteractionEnabled(true);
        button->setExclusiveTouch(true);
        return button;
    }

    void show(const char *title, const char *symbol, const char *hint, bool strong, const Color &color) {
        symbol_->show(symbol, 17, color); // whose ink is 20 wide
        title_->show({title}, strong ? semibold(15) : medium(15), color);
        title_->place(kText - kLensInset, 13, 100, 22);
        hint_->setHidden(!hint);
        if (hint) {
            hint_->show({hint}, medium(14), secondary);
            hint_->placeEnding(kEnd - kLensInset, 14, 20);
        }
    }

    void pointerInteractionWillEnterRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                           uiui::PointerInteractionAnimator &) override {
        if (hovered) hovered(true);
    }
    void pointerInteractionWillExitRegion(uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &,
                                          uiui::PointerInteractionAnimator &) override {
        if (hovered) hovered(false);
    }
    std::optional<uiui::PointerStyle> pointerInteractionStyleForRegion(
        uiui::PointerInteraction &, const std::shared_ptr<uiui::PointerRegion> &) override {
        return std::nullopt;
    }

protected:
    void stateDidChange() override {
        Button::stateDidChange();
        if (pressChanged) pressChanged();
    }

private:
    std::shared_ptr<InkSymbol> symbol_ = InkSymbol::create();
    std::shared_ptr<InkLabel> title_ = InkLabel::create(), hint_ = InkLabel::create();
};
} // namespace

struct SessionMenuPanel::Impl {
    explicit Impl(ShellContext &context) : context_(context) {}

    void build(View &root) {
        glass_ = std::make_shared<uiui::VisualEffectView>(
            uiui::GlassEffect::effectWithStyle(uiui::GlassEffectStyle::Regular));
        glass_->setFrame({0, 0, kWidth, kHeight});
        glass_->setContinuousCornerRadius(28);
        root.addSubview(glass_);
        const auto &body = glass_->contentView();

        // The title starts where the rows do, not in the middle
        title_ = InkLabel::create();
        title_->place(0, 0, kEnd - kEdge, 32);
        auto heading = std::make_shared<View>();
        heading->setBounds({0, 0, kEnd - kEdge, 32});
        heading->addSubview(title_);
        auto item = std::make_shared<uiui::NavigationItem>();
        item->setTitleView(heading);
        item->setHidesBackButton(true);
        auto bar = std::make_shared<uiui::NavigationBar>();
        bar->setFrame({0, kBarTop, kWidth, kBar});
        bar->setItems({item});
        body->addSubview(bar);

        outcome_ = InkLabel::create(24);
        outcome_->place(kEdge, kFirstRow, kEnd - kEdge, 48);
        body->addSubview(outcome_);
        rule_ = menus::makeFill(ink(0x201b18, 0xfff9f1, .160f));
        body->addSubview(rule_);

        lens_ = std::make_shared<uiui::LiquidLensView>(uiui::LiquidLensStyle::Large);
        lens_->setFrame({kLensInset, kFirstRow, kWidth - 2 * kLensInset, kRow});
        const ipr::Size size{kWidth - 2 * kLensInset, kRow};
        lens_->setLensGeometry({size.width / 2, size.height / 2}, size, size);
        lens_->setRestingShadow(uiui::LiquidLensRestingShadow{});
        body->addSubview(lens_);
        ring_ = std::make_shared<FocusRing>();
        ring_->setUserInteractionEnabled(false);
        ring_->setFrame({kLensInset - 4, kFirstRow - 4, kWidth - 2 * kLensInset + 8, kRow + 8});
        body->addSubview(ring_);

        for (size_t i = 0; i < buttons_.size(); ++i) {
            auto &button = buttons_[i];
            button = RowButton::create();
            button->setFrame({kLensInset, i < kCancel ? rowTop(i) : 0, kWidth - 2 * kLensInset, kRow});
            menus::setCorner(*button, kRow / 2);
            button->hovered = [this, i](bool inside) { hover(i, inside); };
            button->pressChanged = [this] { paint(); };
            button->setAction([this, i](auto) { i == kCancel ? disarm() : click(i); });
            body->addSubview(button);
        }
    }

    void update() {
        const bool asking = armed_.has_value();
        const auto &choice = choices[selected_];
        title_->show({asking ? choice.question : "세션"}, semibold(24), primary);
        outcome_->setHidden(!asking);
        if (asking) outcome_->show({choice.outcome}, face("Pretendard-Regular", uiui::FontWeight::Regular, 15), primary);
        for (size_t i = 0; i < choices.size(); ++i) {
            const bool armed = armed_ == i;
            buttons_[i]->setHidden(asking && !armed);
            buttons_[i]->show(choices[i].title, choices[i].symbol, armed ? "한 번 더 누르세요" : nullptr, i == selected_,
                              armed ? danger : primary);
        }
        const auto &cancel = buttons_[kCancel];
        cancel->setHidden(!asking);
        cancel->show("취소", "xmark", nullptr, false, primary);
        if (asking) cancel->setFrame({kLensInset, cancelTop(selected_), kWidth - 2 * kLensInset, kRow});
        const double hair = 1 / surface_->displayScale();
        const double y = rowTop(2) - kGroupGap / 2;
        rule_->setFrame({kText, std::round(y / hair) * hair, kEnd - kText, hair});
        rule_->setHidden(asking);
        View::performWithoutAnimation([&] { lens_->setCenter({kWidth / 2.0, rowTop(selected_) + kRow / 2}); });
        ring_->setFrame({kLensInset - 4, rowTop(selected_) - 4, kWidth - 2 * kLensInset + 8, kRow + 8});
        paint();
    }

    void paint() {
        if (!lens_) return;
        const auto state = [this](size_t i) { return buttons_[i]->isHighlighted() ? 2u : hovered_ == i ? 1u : 0u; };
        lens_->setRestingBackgroundColor((armed_ ? armedFill : chosen)[state(selected_)]);
        buttons_[kCancel]->setBackgroundColor(quiet[state(kCancel)]);
        // An armed row is the only one left, and says so itself
        ring_->setHidden(!byKeyboard_ || armed_);
        ring_->show(point);
    }

    void hover(size_t index, bool inside) {
        if (!visible()) return;
        if (inside) hovered_ = index;
        else if (hovered_ == index) hovered_.reset();
        if (inside && index != kCancel && index != selected_) focus(index, false);
        else paint();
    }

    void focus(size_t index, bool keyboard) {
        if (!visible()) return;
        byKeyboard_ = keyboard;
        armed_.reset();
        selected_ = index;
        update();
    }

    void disarm() {
        if (!armed_) return;
        armed_.reset();
        update();
    }

    // The second half of a double click is not a second thought
    void click(size_t index) {
        const auto now = std::chrono::steady_clock::now();
        if (armed_ == index && now - armedAt_ < std::chrono::milliseconds(400)) return;
        byKeyboard_ = false;
        choose(index);
    }

    void choose(size_t index) {
        if (!visible()) return;
        const auto &choice = choices[index];
        if (choice.question && armed_ != index) {
            selected_ = index;
            armed_ = index;
            armedAt_ = std::chrono::steady_clock::now();
            update();
            return;
        }
        // Submit exactly once, after giving the compositor its keyboard back.
        surface_->dismiss([this, index] {
            auto *system = context_.services.system;
            if (!system) return;
            submitted_ = index;
            (system->*choices[index].perform)();
        });
    }

    // The machine said no. The menu comes back with nothing armed and says so in its first line.
    void failed(const std::string &reason) {
        if (!submitted_ || !reason.starts_with("systemctl") || !choices[*submitted_].failure) return;
        const size_t index = *submitted_;
        open();
        selected_ = index;
        update();
        title_->show({choices[index].failure}, semibold(18), primary);
    }

    bool key(const wl::KeyInput &input) {
        if (!visible() || !input.pressed || input.modifiers & (wl::ModifierLogo | wl::ModifierControl | wl::ModifierAlt))
            return false;
        const auto sym = xkb_keysym_to_lower(input.keysym);
        constexpr size_t count = choices.size();
        if (sym == XKB_KEY_Escape) {
            if (!input.repeats) {
                if (armed_) disarm();
                else close();
            }
        } else if (sym == XKB_KEY_Up || sym == XKB_KEY_Left || sym == XKB_KEY_ISO_Left_Tab ||
                   (sym == XKB_KEY_Tab && input.modifiers & wl::ModifierShift)) {
            focus((selected_ + count - 1) % count, true);
        } else if (sym == XKB_KEY_Down || sym == XKB_KEY_Right || sym == XKB_KEY_Tab) {
            focus((selected_ + 1) % count, true);
        } else if (sym == XKB_KEY_Home || sym == XKB_KEY_End) {
            focus(sym == XKB_KEY_Home ? 0 : count - 1, true);
        } else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter || sym == XKB_KEY_space) {
            if (!input.repeats) choose(selected_);
        } else {
            for (size_t i = 0; i < count; ++i) {
                if (sym == choices[i].key || sym == XKB_KEY_1 + i || sym == XKB_KEY_KP_1 + i) {
                    if (!input.repeats) choose(i);
                    return true;
                }
            }
            return false;
        }
        return true;
    }

    void open() {
        if (visible()) return;
        if (!surface_) {
            wl::LayerConfig config;
            config.nameSpace = "os-session";
            config.layer = wl::Layer::Overlay;
            config.size = {kWidth, kHeight};
            config.keyboard = wl::KeyboardInteractivity::Exclusive;
            surface_ = std::make_unique<menus::PanelSurface>(context_, config, [this](View &root) { build(root); },
                                                             std::nullopt);
            surface_->host().setGlassProfile(glass_, wl::GlassProfile::Regular);
            surface_->host().setAdaptiveAppearance(true);
            // Let Wayland draw the cursor and UiUi arbitrate native hover regions.
            surface_->host().windowScene()->setDrawsPointer(false);
            surface_->host().windowScene()->setPointerLocked(false);
            surface_->host().setKeyHandler([this](const auto &input) { return key(input); });
            surface_->onHidden = [this] {
                armed_.reset();
                hovered_.reset();
                lens_->forceUnliftWithoutAnimations();
            };
            if (appearance_) surface_->setAppearance(*appearance_);
            if (auto *system = context_.services.system)
                connections_.on(system->failed, [this](const std::string &reason) { failed(reason); });
        }
        selected_ = 0;
        armed_.reset();
        hovered_.reset();
        submitted_.reset();
        byKeyboard_ = false;
        update();
        // Only the card's opacity moves: a card of glass keeps its size and its place
        View::performWithoutAnimation([this] { glass_->setAlpha(0); });
        surface_->present();
        View::animate(.16, 0, uiui::AnimationOptions(uiui::AnimationCurve::EaseOut, 1, false, false, false, true),
                      [this] { glass_->setAlpha(1); });
    }

    void close() {
        if (visible()) surface_->dismiss();
    }

    bool visible() const { return surface_ && surface_->isPresented(); }

    ShellContext &context_;
    std::optional<bool> appearance_;
    size_t selected_ = 0;
    std::optional<size_t> armed_, hovered_, submitted_;
    std::chrono::steady_clock::time_point armedAt_;
    bool byKeyboard_ = false;
    std::shared_ptr<uiui::VisualEffectView> glass_;
    std::shared_ptr<InkLabel> title_, outcome_;
    std::shared_ptr<View> rule_;
    std::shared_ptr<FocusRing> ring_;
    std::shared_ptr<uiui::LiquidLensView> lens_;
    std::array<std::shared_ptr<RowButton>, choices.size() + 1> buttons_; // and the one that cancels
    std::unique_ptr<menus::PanelSurface> surface_;
    menus::Connections connections_;
};
SessionMenuPanel::SessionMenuPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
SessionMenuPanel::~SessionMenuPanel() = default;
void SessionMenuPanel::open() { if (impl_) impl_->open(); }
void SessionMenuPanel::close() { if (impl_) impl_->close(); }
void SessionMenuPanel::toggle() { setVisible(!isVisible()); }
void SessionMenuPanel::setVisible(bool visible) { visible ? open() : close(); }
bool SessionMenuPanel::isVisible() const { return impl_ && impl_->visible(); }
void SessionMenuPanel::setAppearance(bool light) {
    if (!impl_) return;
    if (impl_->surface_) impl_->surface_->setAppearance(light);
    else impl_->appearance_ = light;
}
uiui::LinuxHost *SessionMenuPanel::host() const {
    return impl_ && impl_->surface_ ? &impl_->surface_->host() : nullptr;
}
void SessionMenuPanel::shutdown() { impl_.reset(); }

} // namespace os_shell
