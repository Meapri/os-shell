#include "os_shell/menus/notifications_panel.hpp"

#include "kit.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include "os_shell/bar/bar_model.hpp"
#include "os_services/paths.hpp"
#include "UiUi/Animation/Spring.h"
#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Gestures/PanGestureRecognizer/PanGestureRecognizer.h"
#include "UiUi/Interactions/FlexInteraction/FlexInteraction.h"
#include "UiUi/Interactions/PointerInteraction/PointerInteraction.h"
#include "UiUi/Text/AttributedString/AttributedString.h"
#include "UiUi/Views/Button/Button.h"
#include "UiUi/Views/ImageView/ImageView.h"
#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/ProgressView/ProgressView.h"
#include "UiUi/Views/VisualEffectView/VisualEffectView.h"
#include "UiUi/VisualEffects/GlassEffect.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <optional>
#include <utility>
#include <vector>

// Every toast is one sheet of the compositor's Regular glass, and nothing is painted on the sheet: the desktop's color
// runs through it. Words begin at 24, or at 56 beside an app's icon, and end 24 before the other edge.
namespace os_shell {
namespace {
using namespace uiui;
using namespace std::chrono_literals;
using os_services::Notification;
using os_services::NotificationService;
namespace wl = uiui::wayland;

constexpr double kWidth = 360, kRadius = 24, kGap = 12, kMargin = 16;
constexpr double kInset = 24, kBesideIcon = 56, kRight = kWidth - kInset;
constexpr double kPicture = 56, kAction = 36;
constexpr size_t kShown = 3;
// The surface reaches the screen's edge, and leaves room on the left for a card that is dragged away. Only the cards
// take the pointer.
constexpr double kLeft = 96, kTop = kMargin;
constexpr wl::Size kSurface{int(kLeft + kWidth + kMargin), 744};

constexpr double kEnter = .16, kLeave = .11, kRise = 8;

// ---- Color and type ----

Color rgb(unsigned hex, float alpha = 1) {
    return {float(hex >> 16) / 255, float((hex >> 8) & 255) / 255, float(hex & 255) / 255, alpha};
}

// By what lies behind the words: bright, dark
Color tone(unsigned bright, unsigned dark, float alpha = 1) {
    return Color::dynamic([=](const TraitCollection &traits) {
        return rgb(traits.userInterfaceStyle == UserInterfaceStyle::Dark ? dark : bright, alpha);
    });
}

Color ink(float alpha = 1) { return tone(0x201B18, 0xFFF9F1, alpha); }
Color sub() { return tone(0x483C35, 0xE9DBCD); }
Color danger() { return tone(0x942E39, 0xFFBDBB); }

struct Type {
    const char *face;
    FontWeight weight;
    double size, line;

    Font font() const { return Font::named(face, size).value_or(Font::systemFont(size, weight)); }
};
constexpr Type kMeta{"Pretendard-Medium", FontWeight::Medium, 13, 18};
constexpr Type kMetaStrong{"Pretendard-SemiBold", FontWeight::Semibold, 13, 18};
constexpr Type kStrong{"Pretendard-SemiBold", FontWeight::Semibold, 14, 20};
constexpr Type kBody{"Pretendard-Regular", FontWeight::Regular, 15, 24};
constexpr Type kName{"Pretendard-SemiBold", FontWeight::Semibold, 16, 24};

// "오후 2:41", when it came. It never has to be counted on.
std::string clockTime(int64_t wallMs) {
    const std::time_t seconds = wallMs / 1000;
    std::tm local{};
    localtime_r(&seconds, &local);
    char minutes[8];
    std::snprintf(minutes, sizeof minutes, "%02d", local.tm_min);
    return (local.tm_hour < 12 ? "오전 " : "오후 ") + std::to_string((local.tm_hour + 11) % 12 + 1) + ":" + minutes;
}

std::shared_ptr<Label> makeText(
    const std::string &text, const Type &type, const Color &color, size_t lines = 1, TextAlignment alignment = TextAlignment::Left
) {
    auto label = std::make_shared<Label>();
    label->setUserInteractionEnabled(false);
    label->setFont(type.font());
    label->setTextColor(color); // on glass the default would turn vibrant, whatever the text's own attributes say
    label->setNumberOfLines(lines);
    TextAttributes style;
    style.paragraphStyle = ParagraphStyle{
        .alignment = alignment, .lineBreakMode = LineBreakMode::TruncatingTail,
        .lineSpacing = lines > 1 ? std::max(0.0, type.line - label->font().lineHeight()) : 0};
    label->setAttributedText(AttributedString(text, style));
    return label;
}

double widthOf(const Label &label) { return std::ceil(label.sizeThatFits({}).width); }

// ---- Buttons ----

// Its fill answers the pointer and the finger; what is written on it stays as it is.
class ToastButton final : public Button {
public:
    struct Fill {
        Color rest, hover, pressed;
    };

    ToastButton(ButtonConfiguration style, Fill fill, double margin = 0) : fill_(std::move(fill)), margin_(margin) {
        setAutomaticallyUpdatesConfiguration(false);
        enablePointerInteractionWhenCreated();
        style.backgroundColor = fill_.rest;
        setConfiguration(std::move(style));
    }

    std::shared_ptr<PointerEffect> pointerEffectWithPreview(TargetedPreview preview) override {
        auto hover = PointerHoverEffect::effectWithPreview(std::move(preview));
        hover->setPrefersScaledContent(false);
        hover->setPrefersShadow(false);
        hover->setPreferredTintMode(PointerEffectTintMode::None);
        return hover;
    }

    void pointerInteractionWillEnterRegion(
        PointerInteraction &interaction, const std::shared_ptr<PointerRegion> &region, PointerInteractionAnimator &animator
    ) override {
        Button::pointerInteractionWillEnterRegion(interaction, region, animator);
        hovered_ = true;
        paint();
    }

    void pointerInteractionWillExitRegion(
        PointerInteraction &interaction, const std::shared_ptr<PointerRegion> &region, PointerInteractionAnimator &animator
    ) override {
        Button::pointerInteractionWillExitRegion(interaction, region, animator);
        hovered_ = false;
        paint();
    }

    // The target can be larger than what is seen of it
    ipr::Rect backgroundRectForBounds(ipr::Rect bounds) const override {
        return {bounds.origin.x + margin_, bounds.origin.y + margin_, bounds.size.width - 2 * margin_, bounds.size.height - 2 * margin_};
    }

    // A title that is wider than its button is cut within it
    ipr::Rect titleRectForContentRect(ipr::Rect content) const override {
        const auto title = Button::titleRectForContentRect(content);
        return title.size.width > content.size.width ? content : title;
    }

protected:
    void stateDidChange() override {
        Button::stateDidChange();
        paint();
    }

private:
    void paint() {
        const int now = isHighlighted() ? 2 : hovered_ ? 1 : 0;
        if (now == painted_ || !configuration()) return;
        painted_ = now;
        auto style = *configuration();
        style.backgroundColor = now == 2 ? fill_.pressed : now == 1 ? fill_.hover : fill_.rest;
        setConfiguration(style);
    }

    Fill fill_;
    double margin_;
    bool hovered_ = false;
    int painted_ = 0;
};

// ---- A toast ----

// What is seen of a picture that was fitted into a square
os_services::RgbaImage cropped(const os_services::RgbaImage &image) {
    int left = image.width, right = -1, top = image.height, bottom = -1;
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x)
            if (image.pixels[(size_t(y) * size_t(image.width) + size_t(x)) * 4 + 3] > 3) {
                left = std::min(left, x), right = std::max(right, x);
                top = std::min(top, y), bottom = std::max(bottom, y);
            }
    if (right < 0 || (right - left + 1 == image.width && bottom - top + 1 == image.height)) return image;
    os_services::RgbaImage out{.width = right - left + 1, .height = bottom - top + 1, .premultiplied = image.premultiplied, .pixels = {}};
    out.pixels.reserve(size_t(out.width) * size_t(out.height) * 4);
    for (int y = top; y <= bottom; ++y) {
        const auto row = image.pixels.begin() + (ptrdiff_t(y) * image.width + left) * 4;
        out.pixels.insert(out.pixels.end(), row, row + ptrdiff_t(out.width) * 4);
    }
    return out;
}

bool isFile(const std::string &path) { return path.starts_with('/') || path.starts_with("file:"); }

class Toast final : public VisualEffectView {
public:
    enum class Phase { Waiting, Entering, Resting };

    Toast(ShellContext &context, NotificationService &service, uint32_t id)
        : VisualEffectView(GlassEffect::effectWithStyle(GlassEffectStyle::Regular)), context_(context), service_(service), id_(id) {
        setContinuousCornerRadius(kRadius);
    }

    uint32_t id() const { return id_; }
    bool shows(const Notification &note) const {
        return note.receivedMs == received_ && note.progress == value_ && note.summary == summary_ && note.body == body_;
    }

    void attach() {
        auto pan = std::make_shared<PanGestureRecognizer>();
        pan->setHysteresis(7);
        pan->setMaximumNumberOfTouches(1);
        pan->setAllowedScrollTypesMask(ScrollTypeMask::Continuous);
        pan->addTarget(std::static_pointer_cast<Toast>(shared_from_this()), &Toast::drag);
        addGestureRecognizer(pan);
    }

    // The sheet stays the same one when its notification is replaced.
    void show(const Notification &note, double scale) {
        received_ = note.receivedMs;
        value_ = note.progress;
        summary_ = note.summary;
        body_ = note.body;
        if (sheet_) sheet_->removeFromSuperview();
        time_ = nullptr;
        buttons_.clear();
        actions_.clear();
        for (const auto &action : note.actions)
            if (action.key != "default") actions_.push_back(action);

        sheet_ = std::make_shared<View>();
        contentView()->addSubview(sheet_);
        const auto whole = std::make_shared<Button>();
        whole->setAction([this, opens = note.hasDefaultAction](auto) {
            if (opens) service_.invokeAction(id_);
            else service_.dismissToast(id_);
        });
        sheet_->addSubview(whole);

        const auto app = menus::oneLine(note.appName);
        auto title = menus::oneLine(note.summary), text = menus::oneLine(note.body);
        if (title == app && !text.empty()) title.clear();
        if (text == title) text.clear();

        const double left = addIcon(note, scale);
        addSource(app.empty() ? "알림" : app, note, left);
        const double pictured = addPicture(note, scale);
        const double width = kRight - left - (pictured > 0 ? kPicture + 12 : 0);

        double y = 40;
        if (!title.empty()) y += write(title, kName, ink(), 2, left, y, width) + 4;
        if (!text.empty()) y += write(text, kBody, ink(), 3, left, y, width);
        else if (!title.empty()) y -= 4;
        y = std::max(y, pictured);

        if (value_ >= 0) {
            y += 8;
            auto bar = std::make_shared<ProgressView>();
            bar->setUserInteractionEnabled(false);
            bar->setTrackTintColor(ink(.21f));
            bar->setProgressTintColor(ink());
            bar->setProgress(float(std::clamp(value_, 0, 100)) / 100);
            bar->setFrame({left, y + 8, kRight - left - 60, 4});
            sheet_->addSubview(bar);
            write(std::to_string(value_) + "%", kStrong, ink(), 1, kRight - 48, y, 48, TextAlignment::Right);
            y += 20;
        }
        if (!actions_.empty()) {
            actionX_ = left;
            actionY_ = y + 12;
            y = actionY_ + kAction;
            showActions(0);
        }
        height_ = y + 20;
        setBounds({0, 0, kWidth, height_});
        sheet_->setFrame({0, 0, kWidth, height_});
        whole->setFrame(sheet_->bounds());
        addClose();
        reveal(false);
    }

    void setHovered(bool inside) {
        if (inside == hovered_) return;
        hovered_ = inside;
        reveal(true);
    }

    // One filled button on the screen: that of the newest toast that has any
    void setLeading(bool leading) {
        if (leading == leading_) return;
        leading_ = leading;
        if (!buttons_.empty()) showActions(first_);
    }
    bool hasActions() const { return !actions_.empty(); }

    double height() const { return height_; }

    // Where it is, and where it goes
    Phase phase = Phase::Waiting;
    double y = kTop, velocity = 0, to = kTop, age = 0, opacity = 0, rise = 0;

    void place(double scale) {
        const double at = std::round((y + rise) * scale) / scale;
        setCenter({kLeft + kWidth / 2, at + height_ / 2});
        setAlpha(opacity * (1 - std::min(.9, std::abs(dragged_) / 200)));
    }

private:
    double write(
        const std::string &text, const Type &type, const Color &color, size_t lines, double x, double y, double width,
        TextAlignment alignment = TextAlignment::Left
    ) {
        const auto label = makeText(text, type, color, lines, alignment);
        // Whole lines, as many as it needs in this width
        const double height = lines == 1 ? type.line : type.line * std::clamp(std::round(label->sizeThatFits({width, 1000}).height / type.line), 1.0, double(lines));
        label->setFrame({x, y, width, height});
        sheet_->addSubview(label);
        return height;
    }

    // Returns where the words begin: beside the icon, or in its place when there is none
    double addIcon(const Notification &note, double scale) {
        auto *apps = context_.services.apps;
        if (!apps) return kInset;
        std::vector<std::string> names;
        for (const auto &name : {note.appIcon, isFile(note.imagePath) ? std::string() : note.imagePath, note.desktopEntry,
                                 note.appName, os_services::toLowerAscii(note.appName)})
            if (!name.empty()) names.push_back(name);
        const auto art = apps->icons().loadFirst(names, int(std::ceil(24 * scale)));
        const auto image = art ? menus::imageFromRgba(*art, scale) : nullptr;
        if (!image) return kInset;
        auto icon = std::make_shared<ImageView>(image);
        icon->setUserInteractionEnabled(false);
        icon->setContentGravity(ipr::ContentGravity::ResizeAspect);
        icon->setFrame({20, 14, 24, 24}); // its middle beside that of the source
        sheet_->addSubview(icon);
        return kBesideIcon;
    }

    void addSource(const std::string &app, const Notification &note, double left) {
        const double y = 16;
        double right = 304; // the close button's
        const auto time = makeText(clockTime(note.receivedMs), kMeta, sub(), 1, TextAlignment::Right);
        const auto source = makeText(app, kMeta, sub());
        const bool urgent = note.urgency == Notification::Urgency::Critical;
        const auto word = urgent ? makeText("긴급", kMetaStrong, danger()) : nullptr;
        const double tail = urgent ? 8 + widthOf(*word) : 0, whole = widthOf(*source) + tail;
        if (left + whole + 12 <= kRight - widthOf(*time)) {
            time->setFrame({kRight - widthOf(*time), y, widthOf(*time), 18});
            sheet_->addSubview(time);
            time_ = time;
        }
        const double width = std::min(widthOf(*source), right - left - tail);
        source->setFrame({left, y, width, 18});
        sheet_->addSubview(source);
        if (!urgent) return;
        word->setFrame({left + width + 8, y, widthOf(*word), 18});
        sheet_->addSubview(word);
    }

    // What came along with it, at the right in its own proportions. Returns where it ends, 0 without one.
    double addPicture(const Notification &note, double scale) {
        const int pixels = int(std::ceil(kPicture * scale));
        os_services::ImagePtr art;
        if (note.image) art = os_services::IconResolver::scale(*note.image, pixels);
        else if (auto *apps = context_.services.apps; apps && isFile(note.imagePath))
            art = apps->icons().loadFirst({note.imagePath}, pixels);
        if (!art || art->empty()) return 0;
        const auto seen = cropped(*art);
        const auto image = menus::imageFromRgba(seen, scale);
        if (!image) return 0;
        const double width = seen.width / scale, height = seen.height / scale;
        auto picture = std::make_shared<ImageView>(image);
        picture->setUserInteractionEnabled(false);
        picture->setFrame({kRight - width, 44, width, height});
        menus::setCorner(*picture, 8);
        picture->setClipsToBounds(true);
        sheet_->addSubview(picture);
        return 44 + height;
    }

    void addClose() {
        ButtonConfiguration style;
        style.image = menus::symbol("xmark", 12, ImageSymbolWeight::Semibold);
        if (!style.image) style.title = "×";
        style.contentInsets = {};
        style.cornerRadius = 14;
        style.foregroundColor = ink();
        // 36 to hit, 28 to see, as far from the edge as its corner
        close_ = std::make_shared<View>();
        close_->setFrame({312, 8, 36, 36});
        auto button = std::make_shared<ToastButton>(style, ToastButton::Fill{ink(.09f), ink(.16f), ink(.24f)}, 4);
        button->setFrame({0, 0, 36, 36});
        button->setAction([this](auto) { service_.dismissToast(id_); });
        close_->addSubview(button);
        auto flex = std::make_shared<FlexInteraction>();
        flex->setPreferredActivationMode(FlexActivationMode::OnContact);
        flex->setPreferredVariant(FlexVariant::Small);
        close_->addInteraction(flex);
        sheet_->addSubview(close_);
    }

    // The time gives its place to the close button.
    void reveal(bool animated) {
        const auto change = [this] {
            if (time_) time_->setAlpha(hovered_ ? 0 : 1);
            close_->setAlpha(hovered_ ? 1 : 0);
        };
        close_->setUserInteractionEnabled(hovered_);
        if (animated) View::animate(hovered_ ? .08 : .11, 0, AnimationOptions(AnimationCurve::EaseOut, 1, false, false, false, true), change);
        else change();
    }

    // Two at a time; the rest is behind one more button, so a long list does not make the toast grow.
    void showActions(size_t first) {
        first_ = first;
        for (const auto &button : buttons_) button->removeFromSuperview();
        buttons_.clear();
        const bool more = actions_.size() > 2;
        const size_t count = std::min(actions_.size() - first, size_t(2));
        const double widest = (kRight - actionX_ - (more ? kAction + 8 : 0) - double(count - 1) * 8) / double(count);
        const ToastButton::Fill quiet{ink(.09f), ink(.14f), ink(.20f)};
        double x = actionX_;
        const auto add = [&](ButtonConfiguration style, const ToastButton::Fill &fill, double width, auto action) {
            style.cornerRadius = kAction / 2;
            auto button = std::make_shared<ToastButton>(style, fill);
            if (width <= 0) width = std::clamp(std::ceil(button->sizeThatFits({widest, kAction}).width / 2) * 2, 64.0, std::floor(widest));
            button->setFrame({x, actionY_, width, kAction});
            button->setAction(std::move(action));
            sheet_->addSubview(button);
            buttons_.push_back(button);
            x += width + 8;
        };
        for (size_t i = first; i < first + count; ++i) {
            const auto &action = actions_[i];
            const bool filled = leading_ && i == first;
            ButtonConfiguration style;
            style.title = menus::oneLine(action.label.empty() ? action.key : action.label);
            style.titleFont = kStrong.font();
            style.contentInsets = {0, 16, 0, 16};
            style.foregroundColor = filled ? tone(0xFFFFFF, 0x201B18) : ink();
            add(style, filled ? ToastButton::Fill{tone(0xBA4B21, 0xFFC297), tone(0xAC431C, 0xFFCDA9), tone(0x9C3C18, 0xF5B585)} : quiet,
                0, [this, key = action.key](auto) { service_.invokeAction(id_, key); });
        }
        if (!more) return;
        ButtonConfiguration style;
        style.image = menus::symbol("ellipsis", 16);
        if (!style.image) style.title = "…";
        style.contentInsets = {};
        style.foregroundColor = ink();
        add(style, quiet, kAction, [this, next = first + count](auto) { showActions(next >= actions_.size() ? 0 : next); });
    }

    // Follows the finger and gives way less and less. A flick, or half of the way, sends it off.
    void drag(PanGestureRecognizer &pan) {
        const auto delta = pan.translation();
        if (pan.state() == GestureState::Began || pan.state() == GestureState::Changed) {
            const bool sideways = dragged_ != 0 || std::abs(delta.x) > std::abs(delta.y);
            dragged_ = sideways ? 88 * std::tanh(delta.x / 88) : 0;
            setTransform(ipr::Transform3D::translation(dragged_, 0));
            setAlpha(opacity * (1 - std::abs(dragged_) / 200));
            return;
        }
        const double speed = pan.velocity().x;
        if (pan.state() == GestureState::Ended && dragged_ != 0 &&
            (std::abs(delta.x) > 96 || (std::abs(delta.x) > 24 && std::abs(speed) > 500 && speed * delta.x > 0)))
            return service_.dismissToast(id_);
        dragged_ = 0;
        View::animateSpring(.24, .1, 0, 0, {}, [this] {
            setTransform({});
            setAlpha(opacity);
        });
    }

    ShellContext &context_;
    NotificationService &service_;
    const uint32_t id_;
    int64_t received_ = 0;
    int value_ = -1;
    std::string summary_, body_;
    std::shared_ptr<View> sheet_, time_, close_;
    std::vector<os_services::NotificationAction> actions_;
    std::vector<std::shared_ptr<View>> buttons_;
    size_t first_ = 0;
    double height_ = 0, actionX_ = 0, actionY_ = 0, dragged_ = 0;
    bool hovered_ = false, leading_ = false;
};

// ---- The stack ----

// cubic-bezier(.23, 1, .32, 1): most of the way at once, then a soft landing
double easeOut(double x) {
    if (x <= 0 || x >= 1) return std::clamp(x, 0.0, 1.0);
    const auto bezier = [](double a, double b, double t) {
        return 3 * a * t * (1 - t) * (1 - t) + 3 * b * t * t * (1 - t) + t * t * t;
    };
    double low = 0, high = 1;
    for (int i = 0; i < 14; ++i) {
        const double middle = (low + high) / 2;
        (bezier(.23, .32, middle) < x ? low : high) = middle;
    }
    return bezier(1, 1, low);
}

// The newest on top. Sheets never lie on each other, not even on the way: what goes fades where it is, then the others
// move, and what is new comes in when its place is free.
class Stack final : public View {
public:
    Stack(ShellContext &context, NotificationService &service) : context_(context), service_(service) {}

    // The last toast has faded.
    std::function<void()> onEmpty;

    void attach(menus::PanelSurface &panel) {
        panel_ = &panel;
        auto hover = std::make_shared<HoverGestureRecognizer>();
        hover->setPausesWhilePanning(false);
        hover->addTarget(std::static_pointer_cast<Stack>(shared_from_this()), &Stack::hovered);
        addGestureRecognizer(hover);
    }

    bool isEmpty() const { return cards_.empty(); }

    void clear() {
        pointer_.reset();
        for (const auto *list : {&cards_, &leaving_})
            for (const auto &card : *list) card->removeFromSuperview();
        cards_.clear();
        leaving_.clear();
        stale_ = false;
        service_.setHovered(false);
    }

    void refresh(bool redraw = false) {
        const auto &notes = service_.toasts();
        const auto noteOf = [&](uint32_t id) { return std::ranges::find(notes, id, &Notification::id); };
        const double scale = std::max(1.0, panel_->displayScale());

        // Nothing may slide under a pointer that is about to press: with one on a toast, what is new goes below, and
        // takes its place when the pointer has left.
        const auto under = pointer_ ? cardAt(*pointer_) : nullptr;
        const bool held = under && noteOf(under->id()) != notes.end();
        std::vector<const Notification *> order;
        if (held)
            for (const auto &card : cards_)
                if (const auto note = noteOf(card->id()); note != notes.end()) order.push_back(&*note);
        for (const auto &note : notes)
            if (std::ranges::find(order, &note) == order.end()) order.push_back(&note);
        stale_ = false;
        for (size_t i = 0; i < order.size(); ++i) stale_ |= order[i] != &notes[i];

        auto old = std::exchange(cards_, {});
        const auto kept = held ? std::vector<uint32_t>() : inOrder(old, order);
        bool resized = false;
        double y = kTop;
        for (const auto *note : order) {
            if (cards_.size() == kShown) break;
            const auto found = std::ranges::find(old, note->id, [](const auto &card) { return card->id(); });
            // A sheet cannot pass another on its way up, so one that was sent again fades and comes back on top.
            const bool stays = found != old.end() && (held || std::ranges::find(kept, note->id) != kept.end());
            std::shared_ptr<Toast> card;
            if (stays) {
                card = *found;
                const double before = card->height();
                if (redraw || !card->shows(*note)) card->show(*note, scale);
                resized |= card->height() != before;
            } else {
                card = std::make_shared<Toast>(context_, service_, note->id);
                card->show(*note, scale);
                card->attach();
            }
            // Only whole toasts. The others are in the control center.
            if (!cards_.empty() && y + card->height() > available()) break;
            if (stays) old.erase(found);
            else {
                panel_->host().setGlassProfile(card, wl::GlassProfile::Regular);
                addSubview(card);
            }
            card->to = y;
            y += card->height() + kGap;
            cards_.push_back(card);
        }
        for (const auto &card : old) {
            card->setUserInteractionEnabled(false);
            if (card->phase == Toast::Phase::Waiting || resized) card->removeFromSuperview();
            else leaving_.push_back(card);
        }

        // One that has grown pushes the ones below at once.
        const Toast *above = nullptr;
        bool leads = false;
        for (const auto &card : cards_) {
            card->setLeading(!leads && card->hasActions());
            leads |= card->hasActions();
            if (card->phase == Toast::Phase::Waiting) {
                card->y = card->to;
                continue;
            }
            if (above && card->y < above->y + above->height() + kGap) {
                card->y = above->y + above->height() + kGap;
                card->velocity = 0;
            }
            above = card.get();
        }

        std::vector<wl::Rect> input;
        for (const auto &card : cards_) input.push_back({kLeft, card->to, kWidth, card->height()});
        panel_->setInputRegion(std::move(input));
        updateHover();
        place();
        last_.reset();
        setNeedsAnimationUpdate();
    }

private:
    using Cards = std::vector<std::shared_ptr<Toast>>;

    // The toasts that can stay on the screen: the largest part of them that is still in order, and rather those that
    // have not changed
    static std::vector<uint32_t> inOrder(const Cards &old, const std::vector<const Notification *> &order) {
        std::vector<uint32_t> best;
        int score = -1;
        for (unsigned set = 0; set < 1u << old.size(); ++set) {
            std::vector<uint32_t> ids;
            int value = 0;
            auto from = order.begin();
            for (size_t i = 0; i < old.size(); ++i) {
                if (!(set >> i & 1)) continue;
                from = std::find_if(from, order.end(), [&](const auto *note) { return note->id == old[i]->id(); });
                if (from == order.end()) {
                    value = -1;
                    break;
                }
                ids.push_back(old[i]->id());
                value += 4 + old[i]->shows(**from);
            }
            if (value > score) score = value, best = std::move(ids);
        }
        return best;
    }

    // To the lower end of the last toast, on the smallest screen it may be on
    double available() const {
        double height = kSurface.height - 8;
        const auto *system = context_.services.system;
        const auto edge = system ? system->barPrefs().edge : std::string();
        const double bar = edge == "left" || edge == "right" ? 0 : bar::barDepth(false);
        for (const auto &output : context_.app.outputs())
            if (output.size.height > 0) height = std::min(height, output.size.height - bar - kMargin);
        return height;
    }

    bool advanceAnimations(double timestamp) override {
        // A frame that was long in coming moves nothing further than one in time.
        const double step = last_ ? std::clamp(timestamp - *last_, 0.0, 1.0 / 30) : 0;
        last_ = timestamp;
        bool moving = !leaving_.empty();
        std::erase_if(leaving_, [&](const auto &card) {
            card->opacity -= step / kLeave;
            if (card->opacity > 0) return false;
            card->removeFromSuperview();
            return true;
        });
        for (const auto &card : cards_) {
            if (card->phase == Toast::Phase::Waiting) {
                moving = true;
                if (!isFree(*card)) continue;
                card->phase = Toast::Phase::Entering;
                card->age = 0;
            } else if (leaving_.empty() && card->y != card->to) {
                spring_.update(card->y, card->velocity, card->to, step);
                if (std::abs(card->y - card->to) < .1 && std::abs(card->velocity) < 4) card->y = card->to, card->velocity = 0;
                else moving = true;
            }
            if (card->phase != Toast::Phase::Entering) continue;
            card->age += step;
            const double done = easeOut(card->age / kEnter);
            card->opacity = done;
            card->rise = -kRise * (1 - done);
            if (card->age >= kEnter) card->phase = Toast::Phase::Resting;
            else moving = true;
        }
        place();
        if (moving) return true;
        last_.reset();
        if (cards_.empty() && onEmpty) onEmpty();
        return false;
    }

    // Whether no other sheet is in its place, or above it where it comes from
    bool isFree(const Toast &card) const {
        for (const auto *list : {&cards_, &leaving_})
            for (const auto &other : *list) {
                if (other.get() == &card || other->phase == Toast::Phase::Waiting) continue;
                if (other->y < card.to + card.height() + 4 && other->y + other->height() > card.to - kRise - 3.5) return false;
            }
        return true;
    }

    void place() {
        const double scale = std::max(1.0, panel_->displayScale());
        for (const auto *list : {&cards_, &leaving_})
            for (const auto &card : *list) card->place(scale);
    }

    std::shared_ptr<Toast> cardAt(ipr::Point point) const {
        if (point.x < kLeft || point.x >= kLeft + kWidth) return nullptr;
        for (const auto &card : cards_)
            if (point.y >= card->to && point.y < card->to + card->height()) return card;
        return nullptr;
    }

    void hovered(HoverGestureRecognizer &hover) {
        const bool inside = hover.state() == GestureState::Began || hover.state() == GestureState::Changed;
        pointer_ = inside ? hover.locationInView(shared_from_this()) : std::nullopt;
        updateHover();
    }

    void updateHover() {
        const auto under = pointer_ ? cardAt(*pointer_) : nullptr;
        for (const auto &card : cards_) card->setHovered(card == under);
        service_.setHovered(under != nullptr); // which holds the clock
        if (under || !stale_) return;
        stale_ = false;
        panel_->post([this] {
            if (panel_->isPresented()) refresh();
        });
    }

    ShellContext &context_;
    NotificationService &service_;
    menus::PanelSurface *panel_ = nullptr;
    Cards cards_, leaving_;
    std::optional<ipr::Point> pointer_;
    std::optional<double> last_;
    const Spring spring_ = Spring::fromSettlingDuration(.2, .92);
    bool stale_ = false;
};
} // namespace

struct NotificationsPanel::Impl {
    ShellContext &context;
    NotificationService *service;
    std::shared_ptr<Stack> stack;
    std::unique_ptr<menus::PanelSurface> panel;
    // Takes the surface down when the compositor sends no frames to fade in
    wl::Timer deadline;
    std::optional<bool> light;
    bool allowed = true;
    int inset = 0, notes = 0, prefs = 0, icons = 0;

    explicit Impl(ShellContext &ctx)
        : context(ctx), service(ctx.services.notifications), deadline(ctx.app.loop(), [this] { hideEmpty(); }) {
        if (!service) return;
        notes = service->changed.connect([this] {
            // A button can change the service while its own view handles the click.
            if (panel) panel->post([this] { update(); });
            else update();
        });
        if (auto *system = context.services.system) prefs = system->prefsChanged.connect([this] { place(); });
        if (auto *apps = context.services.apps)
            icons = apps->iconThemeChanged.connect([this] {
                if (panel && panel->isPresented()) stack->refresh(true);
            });
        update();
    }

    ~Impl() {
        if (!service) return;
        service->changed.disconnect(notes);
        if (auto *system = context.services.system) system->prefsChanged.disconnect(prefs);
        if (auto *apps = context.services.apps) apps->iconThemeChanged.disconnect(icons);
        if (stack) stack->clear();
    }

    wl::LayerConfig config() const {
        auto result = wl::panels::notifications(kSurface);
        // The margins around the cards are within the surface.
        result.margins = {.top = 0, .right = inset, .bottom = 0, .left = 0};
        if (auto *system = context.services.system) result = menus::clearOfBar(result, system->barPrefs());
        return result;
    }

    void place() {
        if (!panel) return;
        panel->setConfig(config());
        if (panel->isPresented()) panel->host().surface().setLayerConfig(panel->config());
    }

    bool shown() const { return panel && panel->isPresented() && !stack->isEmpty(); }

    void hideEmpty() {
        deadline.stop();
        if (panel && panel->isPresented() && stack->isEmpty()) panel->dismiss();
    }

    void update() {
        if (!allowed || !service) return;
        if (service->toasts().empty()) {
            if (!shown()) return;
            stack->refresh();
            deadline.start(400ms);
            return;
        }
        deadline.stop();
        if (!panel) build();
        stack->refresh();
        if (!panel->isPresented()) panel->present();
    }

    void build() {
        stack = std::make_shared<Stack>(context, *service);
        // The sheets come and go by themselves, the surface as a whole does not move.
        panel = std::make_unique<menus::PanelSurface>(context, config(), [this](View &parent) {
            stack->setFrame({0, 0, double(kSurface.width), double(kSurface.height)});
            parent.addSubview(stack);
        }, std::nullopt);
        stack->attach(*panel);
        stack->onEmpty = [this] { hideEmpty(); };
        panel->host().setAdaptiveAppearance(true);
        if (light) panel->setAppearance(*light);
        // The compositor's own pointer hovers, over the buttons as well
        const auto &scene = panel->host().windowScene();
        scene->setPlatformPointerHovers(true);
        scene->setDrawsPointer(false);
        scene->setPointerLocked(false);
        panel->onHidden = [this] { stack->clear(); };
        panel->onClosed = [this] { stack->clear(); };
    }
};

NotificationsPanel::NotificationsPanel(ShellContext &context) : impl_(std::make_unique<Impl>(context)) {}
NotificationsPanel::~NotificationsPanel() = default;

void NotificationsPanel::setRightInset(int points) {
    if (!impl_) return;
    impl_->inset = std::clamp(points, 0, 32768);
    impl_->place();
}

void NotificationsPanel::setAppearance(bool lightMode) {
    if (!impl_) return;
    impl_->light = lightMode;
    if (impl_->panel) impl_->panel->setAppearance(lightMode);
}

void NotificationsPanel::setVisible(bool visible) {
    if (!impl_ || impl_->allowed == visible) return;
    impl_->allowed = visible;
    if (visible) impl_->update();
    else if (impl_->panel) {
        impl_->deadline.stop();
        impl_->panel->hideNow();
        impl_->stack->clear();
    }
}

bool NotificationsPanel::isVisible() const { return impl_ && impl_->shown(); }
void NotificationsPanel::shutdown() { impl_.reset(); }
LinuxHost *NotificationsPanel::host() const { return impl_ && impl_->panel ? &impl_->panel->host() : nullptr; }

} // namespace os_shell
