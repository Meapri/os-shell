// An answer: scrollable, laid out line by line, following its end while it grows.
//
// Only the lines near the viewport have views, and a growing answer lays out its last line only, so length
// costs nothing while it streams.
#pragma once

#include "agent_logic.hpp"

#include "UiUi/Views/Label/Label.h"
#include "UiUi/Views/ScrollView/ScrollView.h"

#include <memory>
#include <string>
#include <vector>

namespace os_shell::agent {

class TranscriptView final : public uiui::View {
    public:
    enum class Style { Answer, Log };

    static std::shared_ptr<TranscriptView> create(Style style);

    // `key` names what is shown: under a new one the view starts over, at the top, or at the end of something
    // still growing.
    void show(const std::string &key, const std::string &text, bool live);
    // A red line after the text.
    void setError(const std::string &error);
    void scrollToEnd();
    // Forgets everything, views and textures included.
    void clear();

    const std::string &text() const {
        return stream_.text();
    }

    double contentHeight() const {
        return contentHeight_;
    }

    const std::shared_ptr<uiui::ScrollView> &scrollView() const {
        return scroll_;
    }

    size_t liveLabels() const;

    protected:
    void layoutSubviews() override;

    private:
    struct Row {
        TextBlock block;
        double y = 0;
        double height = 0;
        double before = 0;
        std::shared_ptr<uiui::Label> label;
        std::shared_ptr<uiui::View> decoration;
        std::shared_ptr<uiui::Label> marker;
    };
    class Delegate;

    // Parses the text from `offset`, the start of a line, and lays out what comes from there.
    void rebuildFrom(size_t offset, bool inCode);
    void appendRow(TextBlock block);
    void measure(Row &row, double y) const;
    void relayout();
    void contentDidChange();
    void showVisibleRows();
    void removeViews(Row &row);
    void truncateRows(size_t count);
    uiui::AttributedString attributed(const TextBlock &block) const;
    uiui::Font bodyFont(const TextBlock &block) const;
    double indent(const TextBlock &block) const;

    Style style_ = Style::Answer;
    StreamText stream_;
    std::string error_;
    std::vector<Row> rows_;
    // Where the last line starts, which is parsed again when more of it arrives.
    size_t lastLine_ = 0;
    size_t rowsBeforeLastLine_ = 0;
    bool inCodeBeforeLastLine_ = false;
    bool hasErrorRow_ = false;
    double width_ = 0;
    double contentHeight_ = 0;
    bool follows_ = false;
    bool moving_ = false;
    std::shared_ptr<uiui::ScrollView> scroll_;
    std::shared_ptr<uiui::ScrollViewDelegate> delegate_;
    std::shared_ptr<uiui::Label> ruler_;
};

} // namespace os_shell::agent
