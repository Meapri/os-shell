#pragma once

#include "agent_logic.hpp"
#include "widgets.hpp"

namespace os_shell::agent {

// What a task ran, in the order it ran it, behind one line that says how much that was.
class ToolList final {
    public:
    explicit ToolList(Action toggled);
    const ViewPtr &view() const { return view_; }
    // The height it needs, 0 for a task that used no tools. Another task's log starts closed.
    double present(const os_services::AgentTask &task, double width);

    private:
    struct Entry {
        std::string name, detail;
        bool operator==(const Entry &) const = default;
    };
    void rebuild();

    ViewPtr view_, rows_;
    ButtonPtr toggle_;
    std::string taskId_;
    std::vector<Entry> entries_;
    bool open_ = false, built_ = false;
    double width_ = 0, height_ = 0;
};

} // namespace os_shell::agent
