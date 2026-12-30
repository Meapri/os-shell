#pragma once

#include "agent_logic.hpp"
#include "widgets.hpp"

#include <map>

namespace os_shell::agent {

// An answer, straight on the glass, between what introduces it and what can be done with it: all three scroll as
// one. Its settled beginning is measured once: a streaming delta revisits only the open line.
class TranscriptView final : public uiui::ScrollViewDelegate {
    public:
    static std::shared_ptr<TranscriptView> create();
    ViewPtr view() const { return fade_; }
    // The owner's, as wide as the text.
    const ViewPtr &header() const { return header_; }
    const ViewPtr &footer() const { return footer_; }

    struct Heights {
        double header = 0, footer = 0;
    };
    // `frame` is the text's: the view itself is `kBleed` larger at the sides. Follows the end while it is being
    // read there, and otherwise keeps the reader's place.
    void present(const std::string &id, std::string_view text, ipr::Rect frame, Heights around);
    // Of everything, with the space above and below.
    double contentHeight() const;
    void page(int direction);
    void scrollViewDidScroll(uiui::ScrollView &) override;

    private:
    struct Row {
        uiui::AttributedString text;
        std::string marker, sign; // a bullet or a line's number, and what a diff does with the line
        double y = 0, height = 0, signX = 0, inset = 0;
        TextBlock::Kind kind = TextBlock::Kind::Body;
        bool strong = false;
    };
    // Everything before a point in the text.
    struct State {
        size_t rows = 0, bytes = 0;
        double bottom = 0, pause = 0;
        bool inFence = false;
        Listing listing;
    };

    void measure(TextBlock block, const std::optional<CodeLine> &code);
    void parse();
    double textTop() const;
    ViewPtr materialize(const Row &row) const;
    void clear(size_t from);
    void tile();

    std::shared_ptr<uiui::ScrollView> scroll_;
    std::shared_ptr<Fade> fade_;
    ViewPtr header_, footer_;
    LabelPtr ruler_;
    StreamText stream_;
    std::vector<Row> rows_;
    std::map<size_t, ViewPtr> visible_;
    State state_, stable_;
    Heights around_;
    bool layingOut_ = false;
    double width_ = 0;
};

} // namespace os_shell::agent
