#include "os_shell/menus/launcher_panel.hpp"

#include "calculator.hpp"
#include "kit.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include "os_shell/bar/bar_model.hpp"

#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/CollectionViewFlowLayout/CollectionViewFlowLayout.h"
#include "UiUi/Views/LiquidLens/LiquidLensView.h"
#include "UiUi/VisualEffects/GlassEffect.h"
#include "UiUiLinux/LinuxTextField.h"

#include <sys/epoll.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>
#include <utility>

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

const auto primary = ink(0x201b18, 0xfff9f1);
const auto secondary = ink(0x483c35, 0xe9dbcd);
const auto point = ink(0x8d3c1c, 0xffc297);
const auto chosen = ink(0x8d3c1c, 0xffc297, .070f);
const auto held = ink(0x8d3c1c, 0xffc297, .120f);
const auto solid = ink(0xba4b21, 0xffc297);
const auto onSolid = ink(0xffffff, 0x201b18);

// ---- Measures ----

using menus::Entry;
using Kind = Entry::Kind;

// Everything written starts at 24 or 56 and ends 24 before the edge. The first line never moves.
constexpr int kWidth = 544;
constexpr int kHeight = 564;
constexpr double kEdge = 24, kText = 56, kEnd = kWidth - kEdge;
constexpr double kFieldTop = 12, kField = 64, kResults = 84, kFoot = 20;
constexpr double kRow = 48, kTallRow = 56, kAnswer = 88, kNotice = 40;
constexpr double kLensInset = 12;
constexpr double kSymbol = 17; // whose ink is 20 wide
constexpr double kClear = 40, kCopyWidth = 72;

const char *verb(Kind kind) {
    switch (kind) {
        case Kind::Window: return "전환";
        case Kind::App: return "열기";
        case Kind::Task: return "보기";
        case Kind::Calculation: return "복사";
        case Kind::Agent: break; // its title says it
    }
    return "";
}

double heightOf(const Entry &entry) {
    if (entry.kind == Kind::Calculation) return kAnswer;
    return entry.kind == Kind::Agent || entry.detail.empty() || entry.detail == entry.title ? kRow : kTallRow;
}

// Only what is seen is grouped: the exact result, with its sign and exponent, is what gets copied.
std::string answerText(const std::string &answer) {
    std::string text;
    const auto isDigit = [](char ch) { return ch >= '0' && ch <= '9'; };
    const size_t end = std::min(answer.size(), answer.find_first_of(".eE"));
    for (size_t i = 0; i < answer.size(); ++i) {
        text += answer[i] == '-' ? "\u2212" : std::string(1, answer[i]);
        if (i + 1 < end && (end - i - 1) % 3 == 0 && isDigit(answer[i])) text += ',';
    }
    return text;
}

// One line about a formula without a result, and nothing about text that is no formula.
const char *formulaProblem(std::string_view query) {
    std::string product;
    bool digit = false, operation = false;
    for (size_t i = 0; i < query.size(); ++i) {
        const auto rest = query.substr(i);
        const char c = query[i];
        if (rest.starts_with("×") || rest.starts_with("÷")) {
            product += '*';
            operation |= digit;
            ++i;
        } else if (c >= '0' && c <= '9') {
            digit = true;
            product += c;
        } else if (std::string_view("+-*/%^xX").find(c) != std::string_view::npos) {
            operation |= digit;
            product += c == '/' ? '*' : c;
        } else if (std::string_view(" ,.()=").find(c) != std::string_view::npos) {
            product += c;
        } else {
            return nullptr;
        }
    }
    if (!operation || menus::calculate(query)) return nullptr;
    // What works with every division turned into a product had nothing wrong but its divisor
    if (menus::calculate(product)) return "영으로는 나눌 수 없습니다";
    const char last = menus::trimmed(query).back();
    const bool open = std::ranges::count(query, '(') > std::ranges::count(query, ')');
    return open || std::string_view("+-*/^xX(").find(last) != std::string_view::npos || uint8_t(last) >= 0x80
               ? "식을 끝까지 입력하면 결과가 나옵니다"
               : "계산할 수 없는 식입니다";
}

// ---- Results ----

class ResultCell final : public uiui::CollectionViewCell {
public:
    void show(const Entry &entry, std::shared_ptr<const uiui::Image> icon, bool showsVerb) {
        prepare();
        entry_ = entry;
        const bool answer = entry.kind == Kind::Calculation, agent = entry.kind == Kind::Agent;
        const double height = heightOf(entry);
        tall_ = height == kTallRow;
        showsVerb_ = showsVerb && !answer && !agent;
        icon_->setImage(std::move(icon));
        const double middle = answer ? 56 : height / 2;
        icon_->setFrame({kEdge, middle - 10, 20, 20});
        symbol_->setFrame({kEdge - 2, middle - 12, 24, 24});
        icon_->setHidden(!icon_->image());
        symbol_->setHidden(bool(icon_->image()));
        symbol_->show(answer ? "equal" : agent ? "message" : entry.kind == Kind::Window ? "macwindow" : "square.grid.2x2",
                      kSymbol, primary);
        copy_->setHidden(!answer);
        copy_->setFrame({kEnd - kCopyWidth, middle - 20, kCopyWidth, 40});
        style();
    }

    void setSelected(bool selected) override {
        const bool changed = selected != isSelected();
        CollectionViewCell::setSelected(selected);
        if (changed) style();
    }

    std::function<void()> copied;

private:
    void prepare() {
        if (icon_->superview()) return;
        icon_->setContentGravity(ipr::ContentGravity::ResizeAspect);
        icon_->setUserInteractionEnabled(false);
        copy_->setAction([this](auto) { if (copied) copied(); });
        const auto body = contentView();
        for (const std::shared_ptr<View> &view :
             std::initializer_list<std::shared_ptr<View>>{icon_, symbol_, title_, detail_, verb_, copy_})
            body->addSubview(view);
        setBackgroundConfiguration(uiui::BackgroundConfiguration::clear());
    }

    void style() {
        const bool answer = entry_.kind == Kind::Calculation;
        verb_->setHidden(!showsVerb_ || !isSelected());
        if (!verb_->isHidden()) {
            verb_->show({verb(entry_.kind)}, semibold(14), point);
            verb_->placeEnding(kEnd, 0, heightOf(entry_));
        }
        if (answer) {
            constexpr double room = kEnd - kCopyWidth - 16 - kText;
            detail_->setHidden(false);
            detail_->show({"계산 결과"}, medium(14), secondary);
            detail_->place(kText, 8, room, 20);
            Font font = medium(40);
            title_->show({answerText(entry_.id)}, font, primary);
            if (const double width = title_->sizeThatFits({4000, 52}).width; width > room) {
                font = medium(std::max(24.0, std::floor(40 * room / width)));
                title_->show({answerText(entry_.id)}, font, primary);
            }
            title_->place(kText, 30, room, 52);
            uiui::ButtonConfiguration config;
            config.style = isSelected() ? uiui::ButtonConfiguration::Style::Filled : uiui::ButtonConfiguration::Style::Plain;
            config.title = verb(entry_.kind);
            config.titleFont = semibold(14);
            config.contentInsets = {};
            config.cornerRadius = 20;
            config.foregroundColor = isSelected() ? onSolid : point;
            if (isSelected()) config.backgroundColor = solid;
            copy_->setConfiguration(std::move(config));
            return;
        }
        const double room = (showsVerb_ ? kEnd - 48 : kEnd) - kText;
        title_->show({entry_.kind == Kind::Agent ? std::string("에이전트에 질문하기") : entry_.title},
                     isSelected() ? semibold(15) : medium(15), primary);
        title_->place(kText, tall_ ? 7 : 13, room, 22);
        detail_->setHidden(!tall_);
        if (tall_) {
            detail_->show({entry_.detail}, medium(14), secondary);
            detail_->place(kText, 29, room, 20);
        }
    }

    Entry entry_;
    bool tall_ = false, showsVerb_ = false;
    std::shared_ptr<uiui::ImageView> icon_ = std::make_shared<uiui::ImageView>();
    std::shared_ptr<InkSymbol> symbol_ = InkSymbol::create();
    std::shared_ptr<InkLabel> title_ = InkLabel::create(), detail_ = InkLabel::create(), verb_ = InkLabel::create();
    std::shared_ptr<uiui::Button> copy_ = std::make_shared<uiui::Button>();
};

// One collection owns scrolling, reuse and hit testing.
class Results final : public uiui::CollectionViewDataSource,
                      public uiui::CollectionViewDelegateFlowLayout,
                      public uiui::PointerInteractionDelegate {
public:
    explicit Results(ShellContext &context) : icons(context, 32) {}

    void set(std::vector<Entry> next) {
        entries = std::move(next);
        tops.clear();
        double y = 0;
        for (const auto &entry : entries) {
            tops.push_back(y);
            y += heightOf(entry);
        }
        height = y;
        mixed = std::ranges::any_of(entries, [this](const auto &entry) { return entry.kind != entries.front().kind; });
    }
    ipr::Rect row(size_t i) const { return {0, tops[i], double(kWidth), heightOf(entries[i])}; }

    size_t numberOfItemsInSection(uiui::CollectionView &, size_t) override { return entries.size(); }
    std::optional<ipr::Size> sizeForItemAtIndexPath(uiui::CollectionView &, uiui::CollectionViewLayout &,
                                                  const uiui::IndexPath &path) override {
        return row(path.item).size;
    }
    std::shared_ptr<uiui::CollectionViewCell> cellForItemAtIndexPath(uiui::CollectionView &list,
                                                                    const uiui::IndexPath &path) override {
        auto cell = list.dequeueReusableCell<ResultCell>("result", path);
        const auto &entry = entries[path.item];
        const auto &id = entry.kind == Kind::App ? entry.id : entry.icon;
        cell->copied = [this, index = path.item] { activate(index); };
        cell->show(entry, entry.kind == Kind::App || entry.kind == Kind::Window ? icons.app(id, 20, scale) : nullptr, mixed);
        return cell;
    }

    void didSelectItemAtIndexPath(uiui::CollectionView &, const uiui::IndexPath &path) override { activate(path.item); }
    void didHighlightItemAtIndexPath(uiui::CollectionView &, const uiui::IndexPath &path) override { pressed(path.item, true); }
    void didUnhighlightItemAtIndexPath(uiui::CollectionView &, const uiui::IndexPath &path) override { pressed(path.item, false); }
    void scrollViewDidScroll(uiui::ScrollView &) override { scrolled(); }

    std::shared_ptr<uiui::PointerRegion> regionForRequest(uiui::PointerInteraction &interaction,
            const uiui::PointerRegionRequest &request, const std::shared_ptr<uiui::PointerRegion> &) override {
        const auto list = std::static_pointer_cast<uiui::CollectionView>(interaction.view());
        const auto path = list->indexPathForItemAtPoint(request.location);
        if (!path || path->item >= entries.size()) return {};
        // A new query, or an arrow key that scrolled the list, can move content under a still pointer.
        const auto offset = list->contentOffset();
        if (pointer.moved({request.location.x - offset.x, request.location.y - offset.y})) hover(path->item);
        return uiui::PointerRegion::regionWithRect(row(path->item), std::to_string(path->item));
    }

    menus::IconCache icons;
    menus::HoverFilter pointer;
    std::vector<Entry> entries;
    std::vector<double> tops;
    double height = 0, scale = 1;
    // Return does different things on different rows, so the chosen one says which
    bool mixed = false;
    std::function<void(size_t)> activate, hover;
    std::function<void(size_t, bool)> pressed;
    std::function<void()> scrolled;
};

// The backing of what the native field draws. It lies below the field and leaves the composition, the selection and
// the caret alone.
class FieldBacking final : public uiui::Label {
public:
    void follow(ipr::Rect frame, const std::string &text, const Font &font, const uiui::EdgeInsets &insets) {
        const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
        const double pad = 2 / scale, height = std::ceil(font.lineHeight());
        uiui::ParagraphStyle paragraph;
        paragraph.firstLineHeadIndent = pad;
        paragraph.lineBreakMode = uiui::LineBreakMode::Clipping;
        uiui::TextAttributes attributes;
        attributes.paragraphStyle = paragraph;
        setFont(font);
        // The system's label color would turn vibrant on glass, and the backing with it
        setTextColor(primary);
        setAttributedText(uiui::AttributedString(text, attributes));
        const double width = std::ceil(sizeThatFits({4000, height}).width) + 2;
        // The field alone knows how far a longer line is scrolled
        setHidden(width > frame.size.width - insets.left - insets.right);
        setFrame({frame.origin.x + insets.left - pad, frame.origin.y + (frame.size.height - height) / 2, width + pad, height});
    }

protected:
    void layoutSubviews() override {
        Label::layoutSubviews();
        const auto drawn = std::dynamic_pointer_cast<ipr::ImageContent>(layer()->content());
        if (!drawn || drawn == backed_) return;
        const auto &traits = traitCollection();
        const double scale = traits.displayScale > 0 ? traits.displayScale : 1;
        const auto image = backed(*drawn->source(), scale, traits.userInterfaceStyle == uiui::UserInterfaceStyle::Dark, 0, false);
        if (!image) return;
        backed_ = image->makeContent();
        setLayerContents(backed_);
    }

private:
    std::shared_ptr<ipr::ImageContent> backed_;
};

// Watch the asynchronous clipboard child only after the first copy. A minus sign in a result is data.
struct Clipboard {
    explicit Clipboard(wl::EventLoop &loop) {
        watch = loop.watch(reactor.fd(), EPOLLIN, [this](uint32_t) { reactor.dispatch(); });
    }
    os_services::Reactor reactor;
    os_services::ProcessRunner processes{reactor};
    std::unique_ptr<wl::EventLoop::Watch> watch;
};

// What the bar leaves of the output that has the focus. A layer's margin already starts there.
double workHeight(const ShellServices &services) {
    double height = 800;
    if (services.hypr && !services.hypr->monitors().empty()) {
        const auto &monitors = services.hypr->monitors();
        auto it = std::ranges::find_if(monitors, &os_services::HyprMonitor::focused);
        if (it == monitors.end()) it = monitors.begin();
        height = (it->transform % 2 ? it->width : it->height) / (it->scale > 0 ? it->scale : 1);
    }
    if (const auto *system = services.system) {
        const auto &prefs = system->barPrefs();
        if (!prefs.autoHide && (prefs.edge == "top" || prefs.edge == "bottom")) height -= bar::barDepth(false);
    }
    return height;
}
} // namespace

struct LauncherPanel::Impl {
    explicit Impl(ShellContext &context) : context_(context) {}

    void build(View &root) {
        glass_ = std::make_shared<uiui::VisualEffectView>(
            uiui::GlassEffect::effectWithStyle(uiui::GlassEffectStyle::Regular));
        glass_->setContinuousCornerRadius(32);
        root.addSubview(glass_);
        const auto &body = glass_->contentView();
        const auto search = InkSymbol::create("magnifyingglass", kSymbol, primary);
        search->setFrame({kEdge - 2, kFieldTop + kField / 2 - 12, 24, 24});
        body->addSubview(search);

        backing_ = std::make_shared<FieldBacking>();
        backing_->setUserInteractionEnabled(false);
        body->addSubview(backing_);
        field_ = std::make_shared<uiui::LinuxTextField>();
        field_->setFrame(fieldFrame_);
        field_->setContentInsets(kFieldInsets);
        field_->setFont(semibold(24));
        field_->setTextColor(primary);
        field_->setPlaceholder(kPlaceholder);
        field_->setPlaceholderColor(secondary);
        field_->setTintColor(point);
        field_->setOnChange([this](auto &) { if (visible()) refresh(); });
        field_->setOnSubmit([this](auto &) { activate(selected_); });
        field_->setOnCancel([this](auto &) { close(); });
        body->addSubview(field_);

        clear_ = std::make_shared<uiui::Button>();
        clear_->setFrame({kEnd - kClear + 12, kFieldTop + (kField - kClear) / 2, kClear, kClear});
        const auto cross = InkSymbol::create("xmark", 14, secondary);
        cross->setFrame({0, 0, kClear, kClear});
        clear_->addSubview(cross);
        clear_->setAction([this](auto) {
            field_->setText({});
            field_->becomeFirstResponder();
            surface_->host().textInputStateDidChange();
            refresh();
        });
        body->addSubview(clear_);

        notice_ = InkLabel::create();
        body->addSubview(notice_);

        results_ = std::make_shared<Results>(context_);
        results_->activate = [this](size_t index) { activate(index); };
        results_->hover = [this](size_t index) { select(index, false); };
        results_->pressed = [this](size_t, bool down) { lens_->setRestingBackgroundColor(down ? held : chosen); };
        results_->scrolled = [this] { placeLens(); };
        auto layout = std::make_shared<uiui::CollectionViewFlowLayout>();
        layout->setMinimumLineSpacing(0);
        layout->setMinimumInteritemSpacing(0);
        layout->setItemSize({kWidth, kRow});
        list_ = std::make_shared<uiui::CollectionView>(layout);
        list_->registerCellClass<ResultCell>("result");
        list_->setDataSource(results_);
        list_->setDelegate(results_);
        list_->setDelaysContentTouches(false);
        list_->setAlwaysBounceVertical(false);
        list_->setBounces(false);
        list_->setShowsHorizontalScrollIndicator(false);
        list_->setContentInsetAdjustmentBehavior(uiui::ScrollViewContentInsetAdjustmentBehavior::Never);
        list_->topEdgeEffect().setStyle(uiui::ScrollEdgeEffectStyle::Soft);
        list_->setClipsToBounds(true);
        auto interaction = std::make_shared<uiui::PointerInteraction>(results_);
        interaction->setPausesPointerUpdatesWhilePanning(false);
        list_->addInteraction(interaction);
        body->addSubview(list_);

        // The mark of the chosen row stands still below the scrolling letters
        auto track = std::make_shared<View>();
        track->setUserInteractionEnabled(false);
        list_->setBackgroundView(track);
        lens_ = std::make_shared<uiui::LiquidLensView>(uiui::LiquidLensStyle::Large);
        lens_->setRestingBackgroundColor(chosen);
        lens_->setRestingShadow(uiui::LiquidLensRestingShadow{});
        track->addSubview(lens_);
    }

    void placeLens() {
        if (!lens_) return;
        // The answer is marked by its filled button
        const bool shown = selected_ < results_->entries.size() && results_->entries[selected_].kind != Kind::Calculation;
        lens_->setHidden(!shown);
        if (!shown) return;
        const auto row = results_->row(selected_);
        const ipr::Size size{kWidth - 2 * kLensInset, row.size.height};
        View::performWithoutAnimation([&] {
            if (lens_->bounds().size != size) {
                lens_->setBounds({0, 0, size.width, size.height});
                lens_->setLensGeometry({size.width / 2, size.height / 2}, size, size);
            }
            lens_->setCenter({kWidth / 2.0, row.origin.y + row.size.height / 2 - list_->contentOffset().y});
        });
    }

    void mark() {
        std::optional<uiui::IndexPath> path;
        if (selected_ < results_->entries.size()) path = uiui::IndexPath{0, selected_};
        list_->selectItemAtIndexPath(path, false, uiui::CollectionViewScrollPosition::None);
        placeLens();
    }

    void select(size_t index, bool keyboard) {
        if (!visible() || index >= results_->entries.size()) return;
        if (keyboard) {
            pinned_ = true;
            menus::reveal(*list_, results_->row(index));
        }
        if (index == selected_) return;
        selected_ = index;
        lens_->setRestingBackgroundColor(chosen);
        mark();
    }

    // The text keeps its place. Below it, one line when there is nothing to choose, and as many rows as there are.
    void refresh(bool force = false) {
        const auto query = field_->displayText();
        const auto *apps = context_.services.apps;
        const auto *hypr = context_.services.hypr;
        static const std::vector<os_services::HyprWindow> noWindows;
        backing_->follow(fieldFrame_, query.empty() ? kPlaceholder : query, semibold(24), kFieldInsets);
        auto entries = menus::launcherResults(query, hypr ? hypr->windows() : noWindows, apps);
        const bool blank = menus::trimmed(query).empty();
        if (blank && entries.empty() && apps) {
            for (const auto *app : apps->recent(4)) entries.push_back(menus::appEntry(*app));
        }
        const char *notice = blank ? nullptr : formulaProblem(query);
        if (!notice && blank && entries.empty()) notice = "열린 창이 없습니다";
        if (!notice && !blank && entries.size() == 1 && entries[0].kind == Kind::Agent) notice = "일치하는 앱이나 창이 없습니다";
        clear_->setHidden(query.empty());
        const bool sameNotice = notice ? noticeText_ == notice : noticeText_.empty();
        const bool sameQuery = query == query_ && !force;
        if (!force && sameNotice && entries == results_->entries) {
            query_ = query;
            return;
        }
        // What the arrow keys went to stays chosen while it is still among the results
        size_t next = 0;
        if ((sameQuery || pinned_) && selected_ < results_->entries.size()) {
            const auto &old = results_->entries[selected_];
            const auto match = std::ranges::find_if(entries, [&](const auto &entry) {
                return old.kind == entry.kind && (old.kind == Kind::Agent || old.id == entry.id);
            });
            if (match != entries.end()) next = size_t(match - entries.begin());
            else pinned_ = false;
        }
        query_ = query;
        selected_ = next;
        results_->scale = surface_->displayScale();
        results_->set(std::move(entries));

        noticeText_ = notice ? notice : "";
        notice_->setHidden(!notice);
        const double top = kResults + (notice ? kNotice : 0);
        if (notice) {
            notice_->show({noticeText_}, medium(14), secondary);
            notice_->place(kText, kResults, kEnd - kText, kNotice - 8);
        }
        const double height = std::min(results_->height, limit_ - top - kFoot);
        const double total = top + height + kFoot;
        glass_->setFrame({0, 0, kWidth, total});
        surface_->setInputRegion(std::vector<wl::Rect>{{0, 0, kWidth, total}});
        list_->setHidden(results_->entries.empty());
        if (!results_->entries.empty()) {
            list_->setFrame({0, top, kWidth, height});
            list_->topEdgeEffect().setHidden(results_->height <= height);
            list_->reloadData();
            if (!sameQuery) list_->setContentOffset({});
            menus::reveal(*list_, results_->row(selected_));
        }
        mark();
    }

    void activate(size_t index) {
        if (!visible() || index >= results_->entries.size()) return;
        // Results can be recycled as soon as the field resigns focus. Keep just the stable identifier.
        const auto &entry = results_->entries[index];
        surface_->dismiss([this, kind = entry.kind, id = entry.id] {
            switch (kind) {
                case Kind::Window:
                    if (auto *hypr = context_.services.hypr) hypr->focusWindow(id);
                    break;
                case Kind::App:
                    if (auto *apps = context_.services.apps) {
                        if (const auto *app = apps->byId(id)) apps->launch(*app);
                    }
                    break;
                case Kind::Agent:
                    if (context_.actions.openQuickAgent) context_.actions.openQuickAgent(id);
                    break;
                case Kind::Calculation:
                    if (!clipboard_) clipboard_ = std::make_unique<Clipboard>(context_.app.loop());
                    clipboard_->processes.detach({"wl-copy", "--", id});
                    break;
                case Kind::Task:
                    if (context_.actions.openAgentHub) context_.actions.openAgentHub(id);
                    break;
            }
        });
    }

    bool key(const wl::KeyInput &input) {
        if (!visible() || !input.pressed || input.modifiers & (wl::ModifierAlt | wl::ModifierLogo)) return false;
        const auto sym = input.keysym;
        if ((sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) && input.modifiers & wl::ModifierShift) {
            const std::string prompt(menus::trimmed(field_->displayText()));
            if (!input.repeats && context_.actions.openQuickAgent) {
                surface_->dismiss([open = context_.actions.openQuickAgent, prompt] { open(prompt); });
            }
            return true;
        }
        const auto count = results_->entries.size();
        if (count && (sym == XKB_KEY_Up || sym == XKB_KEY_KP_Up || sym == XKB_KEY_ISO_Left_Tab ||
                      (sym == XKB_KEY_Tab && input.modifiers & wl::ModifierShift))) {
            select((selected_ + count - 1) % count, true);
        } else if (count && (sym == XKB_KEY_Down || sym == XKB_KEY_KP_Down || sym == XKB_KEY_Tab)) {
            select((selected_ + 1) % count, true);
        } else {
            // The native field flushes the IME and its pending change notification before onSubmit.
            return false;
        }
        return true;
    }

    void open() {
        if (visible()) return;
        const double work = workHeight(context_.services);
        const double top = std::round(.22 * work);
        limit_ = std::clamp(work - top - kEdge, kResults + kAnswer + kFoot, double(kHeight));
        if (!surface_) {
            wl::LayerConfig config;
            config.nameSpace = "os-launcher";
            config.layer = wl::Layer::Overlay;
            config.anchors = wl::AnchorTop;
            config.size = {kWidth, kHeight};
            config.keyboard = wl::KeyboardInteractivity::Exclusive;
            // The surface keeps a constant buffer. The one glass card and its input region follow the results.
            surface_ = std::make_unique<menus::PanelSurface>(context_, config, [this](View &root) { build(root); },
                                                             std::nullopt);
            surface_->host().setGlassProfile(glass_, wl::GlassProfile::Regular);
            surface_->host().setAdaptiveAppearance(true);
            // Let Wayland draw the cursor and UiUi arbitrate native hover regions.
            surface_->host().windowScene()->setDrawsPointer(false);
            surface_->host().windowScene()->setPointerLocked(false);
            surface_->host().setKeyHandler([this](const auto &input) { return key(input); });
            surface_->onHidden = [this] {
                lens_->forceUnliftWithoutAnimations();
                field_->setText({});
            };
            if (appearance_) surface_->setAppearance(*appearance_);
            if (auto *hypr = context_.services.hypr)
                connections_.on(hypr->changed, [this] { if (visible()) refresh(); });
            if (auto *apps = context_.services.apps) {
                connections_.on(apps->changed, [this] { if (visible()) refresh(); });
                connections_.on(apps->iconThemeChanged, [this] {
                    results_->icons.clear();
                    if (visible()) refresh(true);
                });
            }
        }
        auto config = surface_->config();
        config.margins.top = int32_t(top);
        surface_->setConfig(config);
        field_->setText({});
        results_->pointer.reset();
        pinned_ = false;
        refresh(true);
        surface_->present();
        field_->becomeFirstResponder();
    }

    bool visible() const { return surface_ && surface_->isPresented(); }
    void close() { if (visible()) surface_->dismiss(); }

    static constexpr const char *kPlaceholder = "앱, 창 또는 계산식";
    static constexpr uiui::EdgeInsets kFieldInsets{0, kText, 0, 8};

    ShellContext &context_;
    const ipr::Rect fieldFrame_{0, kFieldTop, kEnd - kClear, kField};
    std::optional<bool> appearance_;
    size_t selected_ = 0;
    // The arrow keys chose the row, not the search
    bool pinned_ = false;
    double limit_ = kHeight;
    std::string query_, noticeText_;
    std::shared_ptr<uiui::VisualEffectView> glass_;
    std::shared_ptr<uiui::LinuxTextField> field_;
    std::shared_ptr<FieldBacking> backing_;
    std::shared_ptr<uiui::Button> clear_;
    std::shared_ptr<InkLabel> notice_;
    std::shared_ptr<Results> results_;
    std::shared_ptr<uiui::CollectionView> list_;
    std::shared_ptr<uiui::LiquidLensView> lens_;
    std::unique_ptr<Clipboard> clipboard_;
    std::unique_ptr<menus::PanelSurface> surface_;
    menus::Connections connections_;
};
LauncherPanel::LauncherPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
LauncherPanel::~LauncherPanel() = default;
void LauncherPanel::open() { if (impl_) impl_->open(); }
void LauncherPanel::close() { if (impl_) impl_->close(); }
void LauncherPanel::toggle() { setVisible(!isVisible()); }
void LauncherPanel::setVisible(bool visible) { visible ? open() : close(); }
bool LauncherPanel::isVisible() const { return impl_ && impl_->visible(); }
void LauncherPanel::setAppearance(bool light) {
    if (!impl_) return;
    if (impl_->surface_) impl_->surface_->setAppearance(light);
    else impl_->appearance_ = light;
}
uiui::LinuxHost *LauncherPanel::host() const {
    return impl_ && impl_->surface_ ? &impl_->surface_->host() : nullptr;
}
void LauncherPanel::shutdown() { impl_.reset(); }

} // namespace os_shell
