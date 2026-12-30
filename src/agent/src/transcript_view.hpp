#pragma once

#include "agent_logic.hpp"
#include "widgets.hpp"
#include <map>

namespace os_shell::agent {

// An answer, straight on the glass. Its settled beginning is measured once: a streaming delta revisits only
// the open paragraph or fence, even if it changes the Markdown.
class TranscriptView final : public uiui::ScrollViewDelegate {
    public:
    static std::shared_ptr<TranscriptView> create();
    const std::shared_ptr<uiui::ScrollView> &view() const { return scroll_; }
    double height() const { return bottom_; }
    // Follows the end while it is being read there, and otherwise keeps the reader's place.
    void present(const std::string &id, std::string_view text, ipr::Rect frame);
    void page(int direction);
    void scrollViewDidScroll(uiui::ScrollView &) override;

    private:
    struct Row {
        uiui::AttributedString text;
        std::string marker;
        double y = 0, height = 0, inset = 0;
        TextBlock::Kind kind = TextBlock::Kind::Body;
    };

    void measure(TextBlock block);
    void parse();
    ViewPtr materialize(const Row &row) const;
    void tile();

    std::shared_ptr<uiui::ScrollView> scroll_;
    LabelPtr ruler_;
    StreamText stream_;
    std::vector<Row> rows_;
    std::map<size_t, ViewPtr> visible_;
    bool layingOut_ = false;
    double width_ = 0, bottom_ = 0;
    size_t stableRows_ = 0, stableBytes_ = 0;
    double stableHeight_ = 0;
    bool stableFence_ = false;
};

} // namespace os_shell::agent
