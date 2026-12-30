#pragma once

#include "agent_logic.hpp"
#include "widgets.hpp"

namespace os_shell::agent {

// What a task ran, in the order it ran it. A line too long for its row opens to all of it.
class ToolList final : public std::enable_shared_from_this<ToolList> {
    public:
    static std::shared_ptr<ToolList> create();
    const std::shared_ptr<uiui::ScrollView> &view() const { return scroll_; }
    void present(const os_services::AgentTask &task, ipr::Rect frame);
    void page(int direction);

    private:
    struct Entry {
        std::string icon, name, detail;
        bool failed = false;
        bool operator==(const Entry &) const = default;
    };
    void rebuild();

    std::shared_ptr<uiui::ScrollView> scroll_;
    std::string taskId_;
    std::vector<Entry> entries_;
    std::optional<size_t> open_;
    double width_ = 0;
};

} // namespace os_shell::agent
