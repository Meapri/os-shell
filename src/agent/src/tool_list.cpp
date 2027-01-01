#include "tool_list.hpp"

namespace os_shell::agent {
using namespace uiui;

namespace {
constexpr double kToggle = 24;
constexpr std::string_view kSeparator = " · ";
} // namespace

ToolList::ToolList(Action toggled) : view_(std::make_shared<View>()) {
    toggle_ = place(view_, makeButton(ButtonConfiguration::Style::Plain, " ", "chevron.down", kToggle,
                                      [this, toggled = std::move(toggled)] {
                                          open_ = !open_;
                                          toggled();
                                      }));
    toggle_->setContentHorizontalAlignment(ButtonHorizontalAlignment::Leading);
    rows_ = place(view_, std::make_shared<View>());
    rows_->setUserInteractionEnabled(false);
}

double ToolList::present(const os_services::AgentTask &task, double width) {
    std::vector<Entry> entries;
    for (const auto &line : task.toolLog) {
        const auto at = line.find(kSeparator);
        entries.push_back({line.substr(0, at), at == line.npos ? "" : oneLine(line.substr(at + kSeparator.size()))});
    }
    if (task.running() && !task.currentTool.empty() && !entries.empty()) entries.back().name += ", 실행 중";
    if (taskId_ != task.id) open_ = false;
    taskId_ = task.id;
    view_->setHidden(entries.empty());
    if (entries.empty()) {
        entries_.clear();
        return 0;
    }
    if (entries != entries_ || width != width_) built_ = false;
    entries_ = std::move(entries);
    width_ = width;
    auto look = *toggle_->configuration();
    const auto title = "도구 " + std::to_string(entries_.size()) + "회";
    if (look.title != title || rows_->isHidden() == open_) {
        look.title = title;
        look.image = symbol(open_ ? "chevron.up" : "chevron.down", 10, ImageSymbolWeight::Semibold);
        look.imagePlacement = ButtonImagePlacement::Trailing;
        look.imagePadding = 6;
        toggle_->setConfiguration(look);
        toggle_->setFrame({0, 0, std::ceil(toggle_->sizeThatFits({}).width) + 8, kToggle});
    }
    rows_->setHidden(!open_);
    if (!open_) return kToggle;
    if (!built_) rebuild();
    return kToggle + 10 + height_;
}

void ToolList::rebuild() {
    built_ = true;
    const auto old = rows_->subviews();
    for (const auto &child : old) child->removeFromSuperview();
    double y = 0;
    for (const auto &entry : entries_) {
        if (y > 0) y += 10;
        place(rows_, makeLabel(font(12.5, FontWeight::Semibold), ink::primary(), entry.name), {0, y, width_, 17});
        y += 17;
        if (entry.detail.empty()) continue;
        auto detail = makeLabel(mono(11.5), ink::sub(), entry.detail);
        detail->setNumberOfLines(0);
        detail->setLineBreakMode(LineBreakMode::WordWrapping);
        const double height = heightOf(detail, width_);
        place(rows_, detail, {0, y + 3, width_, height});
        y += 3 + height;
    }
    height_ = y;
    rows_->setFrame({0, kToggle + 10, width_, height_});
}

} // namespace os_shell::agent
