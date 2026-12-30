#include "menu_popup.hpp"

#include "UiUi/Views/ScrollView/ScrollView.h"

#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <cmath>

namespace os_shell::bar {

using namespace uiui;
namespace color = ui::color;

namespace {
constexpr double kRadius = 14, kPadding = 6;
constexpr double kMinimumWidth = 184, kMaximumWidth = 340;
constexpr double kMark = 24; // the column of check marks and icons
constexpr double kFontSize = 13;
} // namespace

MenuPopup::MenuPopup(ShellContext &context)
    : context_(context), later_(context.app.loop()), overlay_(context, "os-tray-menu") {
    overlay_.onWillHide = [this] { clearContent(); };
}

void MenuPopup::ensureBuilt() {
    if (built_) {
        return;
    }
    built_ = true;
    card_ = ui::glass(kRadius);
    const auto root = overlay_.root();
    root->addSubview(card_);
    overlay_.setGlassProfile(card_, wayland::GlassProfile::Clear);
    root->onBackgroundTap = [this](ui::Button, PointD at) {
        const bool onCard = at.x >= frame_.x && at.y >= frame_.y && at.x <= frame_.right() && at.y <= frame_.bottom();
        if (!onCard) {
            later_.run([this] { close(); });
        }
    };
    root->onLayout = [this] {
        if (card_) {
            card_->setBounds({0, 0, frame_.width, frame_.height});
        }
    };
    overlay_.setKeyHandler([this](const wayland::KeyInput &event) { return key(event); });
}

void MenuPopup::clearContent() {
    for (const auto &icon : icons_) {
        icon->setPicture(nullptr);
    }
    icons_.clear();
    if (card_) {
        for (const auto &view : card_->contentView()->subviews()) {
            view->removeFromSuperview();
        }
    }
    list_.reset();
    views_.clear();
    rows_.clear();
    request_.root = {};
}

void MenuPopup::setAppearance(UserInterfaceStyle style) {
    overlay_.setAppearance(style);
}

void MenuPopup::open(Request request) {
    ensureBuilt();
    if (overlay_.isOpen() && request_.onClosed) {
        request_.onClosed();
    }
    request_ = std::move(request);
    path_.clear();
    overlay_.setAppearance(context_.uiStyle());
    rebuild();
    const double shift = request_.edge == BarEdge::Top ? -8 : request_.edge == BarEdge::Bottom ? 8 : 0;
    const double side = request_.edge == BarEdge::Left ? -8 : request_.edge == BarEdge::Right ? 8 : 0;
    const ipr::Point rest{frame_.x + frame_.width / 2, frame_.y + frame_.height / 2};
    View::performWithoutAnimation([&] {
        overlay_.root()->setAlpha(0);
        card_->setCenter({rest.x + side, rest.y + shift});
    });
    overlay_.open(request_.output, 0.14, [this, rest] {
        overlay_.root()->setAlpha(1);
        card_->setCenter(rest);
    });
}

void MenuPopup::update(os_services::MenuItem root) {
    if (!overlay_.isOpen()) {
        return;
    }
    request_.root = std::move(root);
    while (!menuLevel(request_.root, path_)) {
        path_.pop_back();
    }
    rebuild();
}

namespace {
os_services::MenuItem *findItem(os_services::MenuItem &item, int id) {
    for (auto &child : item.children) {
        if (child.id == id) {
            return &child;
        }
        if (auto *found = findItem(child, id)) {
            return found;
        }
    }
    return nullptr;
}
} // namespace

void MenuPopup::fill(int id, std::vector<os_services::MenuItem> children) {
    if (auto *item = findItem(request_.root, id); item && overlay_.isOpen()) {
        item->children = std::move(children);
        rebuild();
    }
}

void MenuPopup::rebuild() {
    const auto *level = menuLevel(request_.root, path_);
    rows_ = menuRows(*level, path_.empty() ? std::nullopt : std::optional<std::string>(level->label));
    if (rows_.empty()) {
        MenuRow none;
        none.label = "항목 없음";
        none.enabled = false;
        rows_.push_back(std::move(none));
    }
    selected_ = -1;
    for (const auto &icon : icons_) {
        icon->setPicture(nullptr);
    }
    icons_.clear();
    views_.clear();
    for (const auto &view : card_->contentView()->subviews()) {
        view->removeFromSuperview();
    }

    const bool marks = std::ranges::any_of(rows_, [](const MenuRow &row) {
        return row.toggle != os_services::MenuItem::Toggle::None || row.icon || !row.iconName.empty() ||
               row.kind == MenuRow::Kind::Back;
    });
    const double lead = 10 + (marks ? kMark : 0);
    std::vector<std::shared_ptr<Label>> labels;
    double width = kMinimumWidth;
    for (const MenuRow &row : rows_) {
        const auto weight = row.kind == MenuRow::Kind::Back ? FontWeight::Semibold : FontWeight::Medium;
        labels.push_back(ui::label(row.label, kFontSize, weight, color::ink(), TextAlignment::Left));
        width = std::max(width, 2 * kPadding + lead + ui::textWidth(*labels.back()) + (row.submenu ? 26 : 14));
    }
    width = std::ceil(std::min(width, kMaximumWidth));
    const SizeD output = ui::sizeOf(ui::outputInfo(context_.app, request_.output));
    const double content = menuHeight(rows_);
    const double height = std::min(content + 2 * kPadding, output.height - 2 * kEdgeMargin - 80);
    const PointD origin = popupOrigin(request_.edge, request_.anchor, {width, height}, output);
    frame_ = {origin.x, origin.y, width, height};

    list_ = std::make_shared<View>();
    list_->setFrame({0, 0, width, content + 2 * kPadding});
    double y = kPadding;
    for (size_t index = 0; index < rows_.size(); ++index) {
        const MenuRow &row = rows_[index];
        const double rowHeight = menuRowHeight(row);
        if (row.kind == MenuRow::Kind::Separator) {
            auto line = ui::plate(0, color::hairline());
            line->setFrame({kPadding + 8, ui::snap(y + rowHeight / 2), width - 2 * kPadding - 16, 1 / ui::displayScale()});
            list_->addSubview(line);
            views_.push_back(nullptr);
            y += rowHeight;
            continue;
        }
        auto view = ui::Pressable::create(8.0);
        view->setFrame({kPadding, y, width - 2 * kPadding, rowHeight});
        view->setEnabled(row.enabled);
        labels[index]->setFrame({lead, 0, width - 2 * kPadding - lead - (row.submenu ? 24 : 8), rowHeight});
        view->content()->addSubview(labels[index]);

        auto mark = ui::IconView::create();
        mark->setFrame({9, (rowHeight - 16) / 2, 16, 16});
        if (row.kind == MenuRow::Kind::Back) {
            mark->setSymbol("chevron.left", 11, ImageSymbolWeight::Semibold);
        } else if (row.checked) {
            const bool radio = row.toggle == os_services::MenuItem::Toggle::Radio;
            mark->setSymbol(radio ? "circle.fill" : "checkmark", radio ? 6 : 12, ImageSymbolWeight::Bold);
            mark->setTint(color::accent());
        } else if (row.toggle == os_services::MenuItem::Toggle::None) {
            const int pixels = int(std::lround(16 * ui::displayScale()));
            auto picture = row.icon;
            if (!row.iconName.empty() && loadIcon) {
                if (auto named = loadIcon(row.iconName, pixels)) {
                    picture = named;
                }
            }
            if (picture) {
                mark->setPicture(ui::toGlyph(picture, ui::displayScale()));
                icons_.push_back(mark);
            }
        }
        view->content()->addSubview(mark);
        if (row.submenu) {
            auto chevron = ui::IconView::create();
            chevron->setSymbol("chevron.right", 10, ImageSymbolWeight::Semibold);
            chevron->setTint(color::muted());
            chevron->setFrame({width - 2 * kPadding - 22, (rowHeight - 16) / 2, 16, 16});
            view->content()->addSubview(chevron);
        }
        view->onTap = [this, index](ui::Button) { later_.run([this, index] { pick(index); }); };
        view->onHover = [this, index](bool inside) {
            if (inside) {
                select(int(index));
            } else if (selected_ == int(index)) {
                select(-1);
            }
        };
        list_->addSubview(view);
        views_.push_back(view);
        y += rowHeight;
    }
    if (content + 2 * kPadding > height) {
        auto scroll = std::make_shared<ScrollView>();
        scroll->setFrame({0, 0, width, height});
        scroll->setContentSize({width, content + 2 * kPadding});
        scroll->addSubview(list_);
        card_->contentView()->addSubview(scroll);
    } else {
        card_->contentView()->addSubview(list_);
    }
    View::performWithoutAnimation([&] { card_->setFrame(ui::rect(frame_)); });
}

void MenuPopup::select(int index) {
    if (index == selected_) {
        return;
    }
    if (selected_ >= 0 && size_t(selected_) < views_.size() && views_[size_t(selected_)]) {
        views_[size_t(selected_)]->setEngaged(false);
    }
    selected_ = index;
    if (index >= 0 && views_[size_t(index)]) {
        views_[size_t(index)]->setEngaged(true);
    }
}

void MenuPopup::pick(size_t index) {
    if (index >= rows_.size() || !rows_[index].selectable() || !overlay_.isOpen()) {
        return;
    }
    const MenuRow row = rows_[index];
    if (row.kind == MenuRow::Kind::Back) {
        goBack();
    } else if (row.submenu) {
        path_.push_back(row.id);
        if (!menuLevel(request_.root, path_)) {
            path_.pop_back();
            return;
        }
        rebuild();
        if (request_.onLevel) {
            request_.onLevel(row.id);
        }
    } else {
        finish(row.id);
    }
}

void MenuPopup::goBack() {
    if (!path_.empty()) {
        path_.pop_back();
        rebuild();
    }
}

void MenuPopup::finish(int id) {
    const auto chosen = request_.onPick;
    close();
    if (chosen) {
        chosen(id);
    }
}

void MenuPopup::close() {
    if (!overlay_.isOpen()) {
        return;
    }
    overlay_.close(0.1, [this] { overlay_.root()->setAlpha(0); });
    if (const auto closed = std::exchange(request_.onClosed, nullptr)) {
        closed();
    }
}

void MenuPopup::closeNow() {
    request_.onClosed = nullptr;
    overlay_.closeNow();
}

bool MenuPopup::key(const wayland::KeyInput &event) {
    if (!event.pressed || !overlay_.isOpen()) {
        return true;
    }
    switch (event.keysym) {
        case XKB_KEY_Escape:
            later_.run([this] { path_.empty() ? close() : goBack(); });
            break;
        case XKB_KEY_Down:
        case XKB_KEY_Up:
            select(stepMenuRow(rows_, selected_, event.keysym == XKB_KEY_Down ? 1 : -1));
            break;
        case XKB_KEY_Left:
            later_.run([this] { goBack(); });
            break;
        case XKB_KEY_Right:
            if (selected_ < 0 || !rows_[size_t(selected_)].submenu) {
                break;
            }
            [[fallthrough]];
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:
        case XKB_KEY_space:
            if (selected_ >= 0) {
                later_.run([this, index = size_t(selected_)] { pick(index); });
            }
            break;
        default:
            break;
    }
    return true;
}

} // namespace os_shell::bar
