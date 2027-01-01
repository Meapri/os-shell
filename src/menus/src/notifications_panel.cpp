#include "os_shell/menus/notifications_panel.hpp"

#include "kit.hpp"
#include "os_shell/glass.hpp"
#include "model.hpp"
#include "panel_surface.hpp"

#include "os_shell/bar/bar_model.hpp"
#include "os_services/paths.hpp"
#include "UiUi/Animation/Spring.h"
#include "UiUi/Gestures/HoverGestureRecognizer/HoverGestureRecognizer.h"
#include "UiUi/Gestures/PanGestureRecognizer/PanGestureRecognizer.h"
#include "UiUi/VisualEffects/GlassEffect.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <optional>
#include <utility>
#include <vector>

// Every toast is one sheet of the compositor's Regular glass, 308 wide and 8 from the next: an icon of 28, a title, up
// to three lines, and at the lower right what can be done.
namespace os_shell {
namespace {
using namespace uiui;
using namespace std::chrono_literals;
using menus::PanelButton;
using menus::put;
using os_services::Notification;
using os_services::NotificationService;
namespace wl = uiui::wayland;

constexpr double kWidth = 308, kRadius = 22, kGap = menus::kMargin, kMargin = menus::kMargin;
constexpr double kInset = 14, kIcon = 28, kText = 54, kRight = kWidth - 16;
constexpr double kPicture = 48, kAction = 28, kClose = 24;
constexpr size_t kShown = 3;
// The surface reaches the screen's edge, and leaves room on the left for a card that is dragged away. Only the cards
// take the pointer.
constexpr double kLeft = 96, kTop = kMargin;
constexpr wl::Size kSurface{int(kLeft + kWidth + kMargin), 752};

constexpr double kEnter = .16, kLeave = .11, kRise = 8;

// "오후 2:41", when it came: true for as long as the toast stays
std::string clockTime(int64_t wallMs) {
    const std::time_t seconds = wallMs / 1000;
    std::tm local{};
    localtime_r(&seconds, &local);
    char minutes[8];
    std::snprintf(minutes, sizeof minutes, "%02d", local.tm_min);
    return (local.tm_hour < 12 ? "오전 " : "오후 ") + std::to_string((local.tm_hour + 11) % 12 + 1) + ":" + minutes;
}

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

class Toast final : public View {
public:
    enum class Phase { Waiting, Entering, Resting };

    Toast(ShellContext &context, NotificationService &service, uint32_t id)
        : glass(menus::makeGlass(kRadius)), context_(context), service_(service), id_(id) {}

    const menus::Glass glass;

    uint32_t id() const { return id_; }
    bool shows(const Notification &note) const {
        return note.receivedMs == received_ && note.progress == value_ && note.summary == summary_ && note.body == body_;
    }

    void attach() {
        addSubview(glass.sheet);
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
        if (content_) content_->removeFromSuperview();
        buttons_.clear();
        actions_.clear();
        for (const auto &action : note.actions)
            if (action.key != "default") actions_.push_back(action);

        content_ = std::make_shared<View>();
        glass.body->addSubview(content_);
        const auto whole = std::make_shared<Button>();
        whole->setAction([this, opens = note.hasDefaultAction](auto) {
            if (opens) service_.invokeAction(id_);
            else service_.dismissToast(id_);
        });
        content_->addSubview(whole);

        const auto app = menus::oneLine(note.appName);
        auto title = menus::oneLine(note.summary), text = std::string(menus::trimmed(note.body));
        if (title.empty()) title = app.empty() ? "알림" : app;
        if (text == title) text.clear();

        const bool pictured = addIcon(note, scale);
        const double picture = addPicture(note, scale);
        const double width = kRight - kText - (picture > 0 ? kPicture + 10 : 0);

        // Whose it is only when no icon says so
        std::string when = clockTime(note.receivedMs);
        if (note.urgency == Notification::Urgency::Critical) when = "긴급, " + when;
        if (!pictured && !app.empty() && title != app) when = app + ", " + when;
        time_ = menus::makeLabel(11, FontWeight::Medium, menus::tone::sub(), TextAlignment::Right);
        time_->setText(when);
        const double timeWidth = std::min(menus::textWidth(*time_), 130.);
        put(*content_, time_, {kRight - timeWidth, 13, timeWidth, 15});
        write(title, 12.5, FontWeight::Semibold, 1, 12, kRight - kText - timeWidth - 10);

        double y = 30;
        if (!text.empty()) y += write(text, 11.5, FontWeight::Medium, 3, y, width);
        y = std::max({y, picture, kInset + kIcon - 4});
        if (value_ >= 0) {
            const auto bar = put(*content_, menus::makeProgress(), {kText, y + 11, kRight - kText - 44, 6});
            bar->setProgress(float(std::clamp(value_, 0, 100)) / 100);
            const auto percent = menus::makeLabel(11, FontWeight::Medium, menus::tone::sub(), TextAlignment::Right);
            percent->setText(std::to_string(value_) + "%");
            put(*content_, percent, {kRight - 38, y + 6.5, 38, 15});
            y += 21;
        }
        height_ = std::ceil(y) + 14;
        if (!actions_.empty()) {
            actionY_ = std::ceil(y) + 6;
            height_ = actionY_ + kAction + 10;
            showActions(0);
        }
        setBounds({0, 0, kWidth, height_});
        glass.setFrame({0, 0, kWidth, height_});
        content_->setFrame({0, 0, kWidth, height_});
        whole->setFrame(content_->bounds());
        close_ = put(*content_, PanelButton::round("xmark", kClose, 10, [this] { service_.dismissToast(id_); }),
                     {kWidth - 9 - kClose, 8, kClose, kClose});
        reveal(false);
    }

    void setHovered(bool inside) {
        if (inside == hovered_) return;
        hovered_ = inside;
        reveal(true);
    }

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
    // As many whole lines as it needs in this width. Returns their height.
    double write(const std::string &text, double points, FontWeight weight, size_t lines, double y, double width) {
        const auto label = menus::makeLabel(points, weight);
        label->setNumberOfLines(lines);
        label->setText(text);
        const double height = lines == 1 ? 17 : std::ceil(label->sizeThatFits({width, 1000}).height);
        put(*content_, label, {kText, y, width, height});
        return height;
    }

    // False when the bell stands in for the app
    bool addIcon(const Notification &note, double scale) {
        std::vector<std::string> names;
        for (const auto &name : {note.appIcon, isFile(note.imagePath) ? std::string() : note.imagePath, note.desktopEntry,
                                 note.appName, os_services::toLowerAscii(note.appName)})
            if (!name.empty()) names.push_back(name);
        auto *apps = context_.services.apps;
        const auto art = apps ? apps->icons().loadFirst(names, int(std::ceil(kIcon * scale))) : nullptr;
        const auto image = art ? menus::imageFromRgba(*art, scale) : nullptr;
        const ipr::Rect frame{kInset, kInset, kIcon, kIcon};
        if (!image) {
            put(*content_, menus::SymbolView::create("bell.fill", 19), frame);
            return false;
        }
        const auto icon = put(*content_, std::make_shared<ImageView>(image), frame);
        icon->setUserInteractionEnabled(false);
        icon->setContentGravity(ipr::ContentGravity::ResizeAspect);
        return true;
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
        const auto picture = put(*content_, std::make_shared<ImageView>(image), {kRight - width, 35, width, height});
        picture->setUserInteractionEnabled(false);
        menus::setCorner(*picture, 8);
        picture->setClipsToBounds(true);
        return 35 + height;
    }

    // The time gives its place to the close button.
    void reveal(bool animated) {
        const auto change = [this] {
            time_->setAlpha(hovered_ ? 0 : 1);
            close_->setAlpha(hovered_ ? 1 : 0);
        };
        close_->setUserInteractionEnabled(hovered_);
        if (animated) menus::ease(hovered_ ? .08 : .11, change);
        else change();
    }

    // Two at a time from the right, the first one on the white fill. The rest is behind one more button, so a long list
    // does not make the toast grow.
    void showActions(size_t first) {
        for (const auto &button : buttons_) button->removeFromSuperview();
        buttons_.clear();
        const bool more = actions_.size() > 2;
        const size_t count = std::min(actions_.size() - first, size_t(2));
        const double room = kRight - kText + 12 - (more ? kAction + 4 : 0) - double(count - 1) * 4;
        double end = kRight;
        const auto add = [&](const std::shared_ptr<PanelButton> &button, double width) {
            put(*content_, button, {end - width, actionY_, width, kAction});
            buttons_.push_back(button);
            end -= width + 4;
        };
        for (size_t i = first; i < first + count; ++i) {
            const auto &action = actions_[i];
            const auto button = PanelButton::create(
                {.title = menus::oneLine(action.label.empty() ? action.key : action.label), .symbol = {}, .height = kAction,
                 .look = i == first ? PanelButton::Look::Fill : PanelButton::Look::Plain, .inset = 14},
                [this, key = action.key] { service_.invokeAction(id_, key); });
            add(button, std::clamp(button->fittingWidth(), 52., std::floor(room / double(count))));
        }
        if (more)
            add(PanelButton::round("ellipsis", kAction, 13,
                                   [this, next = first + count] { showActions(next >= actions_.size() ? 0 : next); },
                                   PanelButton::Look::Plain), kAction);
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
    std::shared_ptr<View> content_;
    std::shared_ptr<Label> time_;
    std::shared_ptr<PanelButton> close_;
    std::vector<os_services::NotificationAction> actions_;
    std::vector<std::shared_ptr<PanelButton>> buttons_;
    double height_ = 0, actionY_ = 0, dragged_ = 0;
    bool hovered_ = false;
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
                panel_->host().setGlassProfile(card->glass.sheet, kGlassProfile);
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
        for (const auto &card : cards_) {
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
        const double clearance = std::min(kRise + 3.5, kGap - 0.5);
        for (const auto *list : {&cards_, &leaving_})
            for (const auto &other : *list) {
                if (other.get() == &card || other->phase == Toast::Phase::Waiting) continue;
                if (other->y < card.to + card.height() + 4 && other->y + other->height() > card.to - clearance) return false;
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
    std::unique_ptr<wl::Timer> deadline;
    std::optional<bool> light;
    bool allowed = true;
    int inset = 0, notes = 0, prefs = 0, icons = 0;

    explicit Impl(ShellContext &ctx)
        : context(ctx), service(ctx.services.notifications) {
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
        deadline->stop();
        if (panel && panel->isPresented() && stack->isEmpty()) panel->dismiss();
    }

    void update() {
        if (!allowed || !service) return;
        if (service->toasts().empty()) {
            if (!shown()) return;
            stack->refresh();
            deadline->start(400ms);
            return;
        }
        if (!panel) build();
        deadline->stop();
        stack->refresh();
        if (!panel->isPresented()) panel->present();
    }

    // With the first toast, not before
    void build() {
        deadline = std::make_unique<wl::Timer>(context.app.loop(), [this] { hideEmpty(); });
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
        impl_->deadline->stop();
        impl_->panel->hideNow();
        impl_->stack->clear();
    }
}

bool NotificationsPanel::isVisible() const { return impl_ && impl_->shown(); }
void NotificationsPanel::shutdown() { impl_.reset(); }
LinuxHost *NotificationsPanel::host() const { return impl_ && impl_->panel ? &impl_->panel->host() : nullptr; }

} // namespace os_shell
