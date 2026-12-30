#include "tool_list.hpp"

#include <algorithm>
#include <cmath>

namespace os_shell::agent {
using namespace uiui;

namespace {
constexpr double kRow = 56, kText = 32;
constexpr std::string_view kSeparator = " · ";
} // namespace

std::shared_ptr<ToolList> ToolList::create() {
    auto list = std::make_shared<ToolList>();
    list->scroll_ = std::make_shared<ScrollView>();
    quiet(*list->scroll_);
    return list;
}

void ToolList::present(const os_services::AgentTask &task, ipr::Rect frame) {
    std::vector<Entry> entries;
    for (const auto &line : task.toolLog) {
        const auto at = line.find(kSeparator);
        entries.push_back({"terminal", line.substr(0, at),
                           at == line.npos ? "" : oneLine(line.substr(at + kSeparator.size()))});
    }
    if (task.running() && !task.currentTool.empty() && !entries.empty()) entries.back().name += "  실행 중";
    // Next to what it happened after, not in a console of its own.
    if (!task.error.empty()) entries.push_back({"exclamationmark.circle", "실패", oneLine(task.error), true});
    if (entries.empty()) entries.push_back({"", task.running() ? "아직 도구를 사용하지 않았습니다" : "도구를 사용하지 않은 작업입니다", ""});
    const bool same = taskId_ == task.id;
    if (!same) {
        open_.reset();
        scroll_->setContentOffset({0, 0});
    }
    scroll_->setFrame(frame);
    if (same && entries == entries_ && width_ == frame.size.width) return;
    taskId_ = task.id;
    entries_ = std::move(entries);
    width_ = frame.size.width;
    rebuild();
}

void ToolList::rebuild() {
    const auto old = scroll_->subviews();
    for (const auto &child : old)
        if (std::dynamic_pointer_cast<InkButton>(child) || std::dynamic_pointer_cast<InkText>(child) ||
            std::dynamic_pointer_cast<InkIcon>(child)) child->removeFromSuperview();
    double y = 0;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const auto &entry = entries_[i];
        const double x = entry.icon.empty() ? 0 : kText;
        const double room = width_ - x - 8;
        auto detail = InkText::create(entry.failed ? font(14) : mono(13), entry.failed ? ink::danger() : ink::sub());
        const bool open = open_ == i;
        if (open) detail->setNumberOfLines(0);
        detail->setText(entry.detail);
        const bool longer = detail->textWidth() > room - 24;
        const double height = open ? std::ceil(detail->sizeThatFits({room - 24, 0}).height) : 20;
        const double row = std::max(kRow, 36 + height);
        if (longer || open) {
            auto button = InkButton::create({}, [weak = weak_from_this(), i] {
                const auto self = weak.lock();
                if (!self) return;
                self->open_ = self->open_ == i ? std::nullopt : std::optional(i);
                self->rebuild();
            });
            button->setPlate(12);
            place(scroll_, button, {-8, y, width_ + 8, row});
            place(scroll_, InkIcon::create(open ? "chevron.up" : "chevron.down", 12, ink::sub()), {width_ - 24, y + 18, 20, 20});
        }
        if (!entry.icon.empty())
            place(scroll_, InkIcon::create(entry.icon, 16, entry.failed ? ink::danger() : ink::primary()), {0, y + 8, 20, 20});
        auto name = InkText::create(font(15), entry.failed ? ink::danger() : ink::primary(), entry.name);
        place(scroll_, name, {x, y + 7, room, 22});
        place(scroll_, detail, {x, y + 29, longer ? room - 24 : room, height});
        y += row;
    }
    scroll_->setContentSize({width_, y});
}

void ToolList::page(int direction) {
    const double y = std::clamp(scroll_->contentOffset().y + direction * std::max(20., scroll_->bounds().size.height - 40),
                                scroll_->minimumContentOffset().y, scroll_->maximumContentOffset().y);
    scroll_->setContentOffset({0, y}, true);
}

} // namespace os_shell::agent
