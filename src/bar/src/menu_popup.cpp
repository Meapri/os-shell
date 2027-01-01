#include "menu_popup.hpp"

#include "UiUi/Views/ScrollView/ScrollEdgeEffect.h"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <cmath>
#include <utility>

namespace os_shell::bar {
using namespace uiui;
using os_services::MenuItem;

namespace {
constexpr double kPad = 6, kRadius = 18; // of the glass, and from it to the rows
constexpr double kIconCenter = 19, kTextLead = 36, kLead = 12; // in a row
constexpr double kSymbol = 13;
constexpr double kMinWidth = 184, kMaxWidth = 296;
constexpr double kRise = .14, kFall = .11, kTravel = 4;

MenuItem *findItem(MenuItem &item, int id) {
    if (item.id == id) return &item;
    for (auto &child : item.children) {
        if (auto *found = findItem(child, id)) return found;
    }
    return nullptr;
}

MenuItem *childOf(MenuItem &item, int id) {
    const auto found = std::ranges::find(item.children, id, &MenuItem::id);
    return found == item.children.end() ? nullptr : &*found;
}

bool containsPoint(RectD frame, PointD p) {
    return p.x >= frame.x && p.x < frame.right() && p.y >= frame.y && p.y < frame.bottom();
}

ipr::Transform3D towards(BarEdge edge, double way) {
    auto moved = ipr::Transform3D::identity;
    const bool rail = edge == BarEdge::Left || edge == BarEdge::Right;
    (rail ? moved.m41 : moved.m42) = edge == BarEdge::Bottom || edge == BarEdge::Right ? way : -way;
    return moved;
}
} // namespace

MenuPopup::MenuPopup(ShellContext &context)
    : context_(context), later_(context.app.loop()), overlay_(context, "os-tray-menu") {
    overlay_.onWillHide = [this] {
        notifyClosed();
        clearContent();
    };
}

void MenuPopup::build() {
    if (card_) return;
    holder_ = std::make_shared<View>();
    card_ = ui::glass(kRadius);
    overlay_.root()->addSubview(holder_);
    holder_->addSubview(card_);
    overlay_.root()->onBackgroundTap = [this](ui::Button, PointD point) {
        if (!containsPoint(frame_, point)) {
            later_.run([this] { close(); });
        }
    };
    overlay_.setKeyHandler([this](const auto &event) { return key(event); });
}

void MenuPopup::clearContent() {
    ++revision_;
    if (content_) content_->removeFromSuperview();
    content_.reset();
    list_.reset();
    rows_.clear();
    boxes_.clear();
    buttons_.clear();
    selected_ = -1;
    stale_ = false;
}

void MenuPopup::open(Request request) {
    if (isOpen()) notifyClosed();
    build();
    request_ = std::move(request);
    path_.clear();
    View::performWithoutAnimation([&] {
        rebuild();
        holder_->setAlpha(.02);
        content_->setTransform(towards(request_.edge, kTravel));
    });
    overlay_.open(request_.output, kRise, [this] {
        holder_->setAlpha(1);
        if (content_) content_->setTransform(ipr::Transform3D::identity);
    });
}

bool MenuPopup::update(MenuItem root) {
    if (!isOpen()) return false;
    // A level its app fills only when it is asked for that one stays as it is: the whole tree comes without it
    for (MenuItem *now = &request_.root, *next = &root; const int id : path_) {
        now = childOf(*now, id), next = childOf(*next, id);
        if (!now || !next) break;
        if (next->children.empty()) next->children = now->children;
    }
    if (sameMenu(request_.root, root)) return false;
    request_.root = std::move(root);
    refresh();
    return true;
}

// Not while a row is pressed, whose click would be lost along with it. Letting go comes back here.
void MenuPopup::refresh() {
    stale_ = std::ranges::any_of(buttons_, [](const auto &button) { return button && button->isTracking(); });
    if (!stale_) rebuild(true);
}

void MenuPopup::fill(int id, std::vector<MenuItem> children) {
    if (!isOpen()) return;
    if (auto *item = findItem(request_.root, id)) {
        if (std::ranges::equal(item->children, children, sameMenu)) return;
        item->children = std::move(children);
        if (!path_.empty() && path_.back() == id) refresh();
    }
}

std::shared_ptr<const Image> MenuPopup::rowIcon(const MenuRow &row) const {
    if (row.kind == MenuRow::Kind::Back) return ui::symbol("chevron.left", kSymbol);
    if (path_.empty()) {
        const auto known = request_.symbols.find(row.id);
        if (known != request_.symbols.end()) return ui::symbol(known->second, kSymbol);
    }
    auto image = row.icon;
    if (!image && !row.iconName.empty() && context_.services.apps) {
        image = context_.services.apps->icons().load(row.iconName, int(std::lround(16 * ui::displayScale())));
    }
    return image ? ui::toGlyph(image, double(std::max(image->width, image->height)) / 16) : nullptr;
}

void MenuPopup::rebuild(bool preserve) {
    while (!menuLevel(request_.root, path_)) path_.pop_back(); // the app took the level away
    const auto *level = menuLevel(request_.root, path_);
    const double scroll = preserve && list_ ? list_->contentOffset().y : 0;
    std::optional<int> selected;
    if (preserve && selected_ >= 0) selected = rows_[size_t(selected_)].id;
    clearContent();
    const auto revision = revision_;
    const bool nested = !path_.empty();
    rows_ = menuRows(*level, nested ? std::optional<std::string>(level->label) : std::nullopt);
    if (rows_.empty() || (nested && rows_.size() == 1)) {
        MenuRow empty;
        empty.label = "사용할 수 있는 항목이 없어요";
        empty.enabled = false;
        rows_.push_back(std::move(empty));
    }

    std::vector<std::shared_ptr<const Image>> icons;
    bool pictured = false;
    double widest = 0;
    const auto measure = ui::label("", 12.5, FontWeight::Semibold, ui::color::ink());
    for (const auto &row : rows_) {
        const bool item = row.kind != MenuRow::Kind::Separator;
        icons.push_back(item ? rowIcon(row) : nullptr);
        pictured |= bool(icons.back());
        if (!item) continue;
        ui::setText(*measure, row.label);
        widest = std::max(widest, ui::textWidth(*measure) + (row.submenu || row.checked ? 24 : 0));
    }
    const double lead = pictured ? kTextLead : kLead;

    const auto output = ui::sizeOf(ui::outputInfo(context_.app, request_.output));
    const bool rail = request_.edge == BarEdge::Left || request_.edge == BarEdge::Right;
    const double beside = barDepth(rail) + kGap + kEndMargin, along = 2 * kEndMargin;
    const double width = std::max(1., std::min(std::clamp(std::ceil(2 * kPad + lead + widest + kLead), kMinWidth, kMaxWidth),
                                               output.width - (rail ? beside : along)));
    const double height = menuHeight(rows_) + 2 * kPad;
    const double viewport = std::max(1., std::min(height, output.height - (rail ? along : beside)));
    const SizeD size{width, viewport};
    const auto at = request_.at ? menuOrigin(*request_.at, size, output) : popupOrigin(request_.edge, request_.anchor, size, output);
    frame_ = {at.x, at.y, size.width, size.height};
    holder_->setFrame(ui::rect(frame_));
    card_->setFrame({0, 0, size.width, size.height});
    content_ = std::make_shared<View>();
    content_->setFrame({0, 0, size.width, size.height});
    ui::lay(*card_, content_);

    // As large as the glass, so that the shadow of a pill has room, and a long menu goes on to its ends
    const double inner = width - 2 * kPad;
    list_ = std::make_shared<ScrollView>();
    list_->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
    list_->setFrame({0, 0, width, viewport});
    list_->setContentSize({width, height});
    list_->setBounces(false);
    list_->setDelaysContentTouches(false);
    list_->setScrollEnabled(height > viewport);
    list_->setShowsHorizontalScrollIndicator(false);
    list_->topEdgeEffect().setStyle(ScrollEdgeEffectStyle::Soft);
    list_->topEdgeEffect().setHidden(height <= viewport);
    if (height > viewport) ui::setRadius(*content_, kRadius), content_->setClipsToBounds(true);
    content_->addSubview(list_);

    double y = kPad;
    int restore = -1;
    for (size_t index = 0; index < rows_.size(); ++index) {
        const auto &row = rows_[index];
        const RectD box{kPad, y, inner, menuRowHeight(row)};
        boxes_.push_back(box);
        buttons_.emplace_back();
        y += box.height;
        if (row.kind == MenuRow::Kind::Separator) {
            const auto line = ui::plate(0, ui::color::hairline());
            line->setFrame({kPad + kLead, ui::snap(box.y + (box.height - 1) / 2), inner - 2 * kLead, 1});
            list_->addSubview(line);
            continue;
        }
        const auto button = ui::ActionButton::create();
        buttons_.back() = button;
        button->setFrame(ui::rect(box));
        button->seat({0, 0, box.width, box.height}, kRadius - kPad);
        button->setUserInteractionEnabled(row.selectable());
        const auto &color = row.selectable() ? ui::color::ink() : ui::color::faint();
        if (icons[index]) {
            const auto picture = ui::IconView::create(color);
            picture->setImage(icons[index]);
            picture->setFrame({kIconCenter - 12, 0, 24, box.height});
            button->add(picture);
        }
        const bool strong = row.checked || row.kind == MenuRow::Kind::Back, tail = row.submenu || row.checked;
        const auto label = ui::label(row.label, 12.5, strong ? FontWeight::Semibold : FontWeight::Medium, color, TextAlignment::Left);
        label->setFrame({lead, 0, inner - lead - kLead - (tail ? 24 : 0), box.height});
        button->add(label);
        if (tail) {
            const auto mark = ui::IconView::create(row.submenu ? "chevron.right" : "checkmark", row.submenu ? 10 : 12, ImageSymbolWeight::Semibold);
            mark->setTint(color);
            mark->setFrame({inner - 24, 0, 14, box.height});
            button->add(mark);
        }
        button->onHover = [this, revision, index](bool inside) {
            if (revision != revision_ || !isOpen()) return;
            if (inside) select(int(index));
            else if (selected_ == int(index)) select(-1);
        };
        button->addAction([this](const auto &) {
            later_.run([this] {
                if (stale_ && isOpen()) refresh();
            });
        }, ControlEvent::TouchUpOutside | ControlEvent::TouchCancel);
        button->setAction([this, revision, index](const auto &) {
            later_.run([this, revision, index] {
                if (revision == revision_) pick(index);
            });
        });
        list_->addSubview(button);
        if (selected == row.id && row.selectable()) restore = int(index);
    }
    if (scroll > 0) list_->setContentOffset({0, std::min(scroll, height - viewport)});
    if (restore >= 0) select(restore);
}

void MenuPopup::select(int index, bool keyboard) {
    if (!list_) return;
    if (index >= 0 && keyboard) list_->scrollRectToVisible(ui::rect(boxes_[size_t(index)]));
    if (selected_ == index) return;
    if (selected_ >= 0) buttons_[size_t(selected_)]->choose(false, keyboard ? 0 : .11);
    selected_ = index;
    if (index >= 0) buttons_[size_t(index)]->choose(true, keyboard ? 0 : .08);
}

void MenuPopup::pick(size_t index) {
    if (!isOpen() || index >= rows_.size()) return;
    const auto &row = rows_[index];
    if (!row.selectable()) return;
    if (row.kind == MenuRow::Kind::Back) return goBack();
    const int id = row.id;
    if (row.submenu) {
        path_.push_back(id);
        rebuild();
        if (request_.onLevel) request_.onLevel(id);
    } else {
        close([pick = request_.onPick, id] {
            if (pick) pick(id);
        });
    }
}

void MenuPopup::goBack() {
    if (path_.empty() || !isOpen()) return;
    const int id = path_.back();
    path_.pop_back();
    rebuild();
    const auto item = std::ranges::find(rows_, id, &MenuRow::id);
    if (item != rows_.end() && item->selectable()) select(int(item - rows_.begin()), true);
}

void MenuPopup::notifyClosed() {
    if (auto closed = std::exchange(request_.onClosed, {})) closed();
}

void MenuPopup::close(std::function<void()> after) {
    if (!isOpen()) return;
    overlay_.close(kFall, [this] { holder_->setAlpha(0); }, std::move(after));
    notifyClosed();
}

void MenuPopup::closeNow() {
    overlay_.closeNow();
    notifyClosed();
}

bool MenuPopup::key(const wayland::KeyInput &event) {
    if (!event.pressed || !isOpen()) return true;
    switch (event.keysym) {
        case XKB_KEY_Escape:
            later_.run([this] { path_.empty() ? close() : goBack(); });
            break;
        case XKB_KEY_Home:
        case XKB_KEY_End:
            select(stepMenuRow(rows_, -1, event.keysym == XKB_KEY_Home ? 1 : -1), true);
            break;
        case XKB_KEY_Down:
        case XKB_KEY_Up:
            select(stepMenuRow(rows_, selected_, event.keysym == XKB_KEY_Down ? 1 : -1), true);
            break;
        case XKB_KEY_Left:
            later_.run([this] { goBack(); });
            break;
        case XKB_KEY_Right:
            if (selected_ < 0 || !rows_[size_t(selected_)].submenu) break;
            [[fallthrough]];
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:
        case XKB_KEY_space:
            if (selected_ >= 0) {
                later_.run([this, revision = revision_, index = size_t(selected_)] {
                    if (revision == revision_) pick(index);
                });
            }
            break;
        default: break;
    }
    return true;
}

} // namespace os_shell::bar
