#include "transcript_view.hpp"

#include "widgets.hpp"

#include <algorithm>
#include <cmath>

namespace os_shell::agent {

using namespace uiui;

namespace {
constexpr double kOverscan = 240;
constexpr double kScrollerGutter = 12;
// A line is split here, so no label grows taller than a texture can be.
constexpr size_t kLineBytes = 3000;
// This close to the end counts as at the end.
constexpr double kFollowSlack = 20;

size_t splitPoint(std::string_view line) {
    if (line.size() <= kLineBytes) {
        return line.size();
    }
    if (const auto space = line.rfind(' ', kLineBytes); space != line.npos && space > kLineBytes / 2) {
        return space + 1;
    }
    size_t end = kLineBytes;
    while (end > 0 && (static_cast<unsigned char>(line[end]) & 0xC0) == 0x80) {
        --end;
    }
    return end;
}
} // namespace

class TranscriptView::Delegate final : public ScrollViewDelegate {
    public:
    explicit Delegate(TranscriptView &owner) : owner_(owner) {}

    void scrollViewDidScroll(ScrollView &scroll) override {
        if (!owner_.moving_) {
            owner_.follows_ = scroll.contentOffset().y >= scroll.maximumContentOffset().y - kFollowSlack;
        }
        owner_.showVisibleRows();
    }

    private:
    TranscriptView &owner_;
};

std::shared_ptr<TranscriptView> TranscriptView::create(Style style) {
    auto view = std::make_shared<TranscriptView>();
    view->style_ = style;
    view->scroll_ = std::make_shared<ScrollView>();
    view->scroll_->setShowsHorizontalScrollIndicator(false);
    view->scroll_->setContentInsetAdjustmentBehavior(ScrollViewContentInsetAdjustmentBehavior::Never);
    view->scroll_->setClipsToBounds(true);
    view->delegate_ = std::make_shared<Delegate>(*view);
    view->scroll_->setDelegate(view->delegate_);
    view->ruler_ = std::make_shared<Label>();
    view->ruler_->setNumberOfLines(0);
    view->ruler_->setLineBreakMode(LineBreakMode::WordWrapping);
    view->addSubview(view->scroll_);
    return view;
}

void TranscriptView::show(const std::string &key, const std::string &text, bool live) {
    // Trailing blank lines would scroll a short answer away.
    std::string_view shown = text;
    shown = shown.substr(0, shown.find_last_not_of(" \n\t\r") + 1);
    const bool sameAnswer = key == stream_.key();
    switch (stream_.sync(key, shown)) {
        case StreamText::Change::None:
            return;
        case StreamText::Change::Appended:
            truncateRows(rowsBeforeLastLine_);
            rebuildFrom(lastLine_, inCodeBeforeLastLine_);
            break;
        case StreamText::Change::Replaced:
            truncateRows(0);
            rebuildFrom(0, false);
            if (!sameAnswer) {
                follows_ = live;
                moving_ = true;
                scroll_->setContentOffset({0, 0});
                moving_ = false;
            }
            break;
    }
    contentDidChange();
}

void TranscriptView::setError(const std::string &error) {
    if (error == error_) {
        return;
    }
    error_ = error;
    truncateRows(rowsBeforeLastLine_);
    rebuildFrom(lastLine_, inCodeBeforeLastLine_);
    contentDidChange();
}

void TranscriptView::scrollToEnd() {
    follows_ = true;
    contentDidChange();
}

void TranscriptView::clear() {
    truncateRows(0);
    stream_ = {};
    error_.clear();
    lastLine_ = rowsBeforeLastLine_ = 0;
    inCodeBeforeLastLine_ = false;
    contentDidChange();
}

size_t TranscriptView::liveLabels() const {
    return size_t(std::ranges::count_if(rows_, [](const Row &row) { return row.label != nullptr; }));
}

void TranscriptView::layoutSubviews() {
    View::layoutSubviews();
    scroll_->setFrame(bounds());
    if (width_ != bounds().size.width) {
        width_ = bounds().size.width;
        relayout();
    }
    contentDidChange();
}

void TranscriptView::rebuildFrom(size_t offset, bool inCode) {
    const std::string_view text = stream_.text();
    while (offset < text.size()) {
        lastLine_ = offset;
        rowsBeforeLastLine_ = rows_.size();
        inCodeBeforeLastLine_ = inCode;
        const auto newline = text.find('\n', offset);
        const auto end = newline == text.npos ? text.size() : newline;
        auto line = text.substr(offset, end - offset);
        offset = end + 1;
        do {
            const auto length = splitPoint(line);
            TextBlock block;
            if (parseLine(line.substr(0, length), inCode, block)) {
                appendRow(std::move(block));
            }
            line.remove_prefix(length);
        } while (!line.empty());
    }
    if (!error_.empty()) {
        TextBlock block;
        block.spans.push_back({error_, false, false});
        appendRow(std::move(block));
        hasErrorRow_ = true;
    }
}

void TranscriptView::appendRow(TextBlock block) {
    Row row;
    row.block = std::move(block);
    measure(row, contentHeight_);
    contentHeight_ = row.y + row.height;
    rows_.push_back(std::move(row));
}

Font TranscriptView::bodyFont(const TextBlock &block) const {
    if (style_ == Style::Log) {
        return font(12);
    }
    switch (block.kind) {
        case TextBlock::Kind::Heading:
            return font(block.level <= 1 ? 18 : block.level == 2 ? 16.5 : 15, FontWeight::Semibold);
        case TextBlock::Kind::Code:
            return monospacedFont(12.5);
        default:
            return font(14.5);
    }
}

double TranscriptView::indent(const TextBlock &block) const {
    switch (block.kind) {
        case TextBlock::Kind::Bullet:
            return 18 + 16 * block.level;
        case TextBlock::Kind::Code:
            return 12;
        default:
            return 0;
    }
}

AttributedString TranscriptView::attributed(const TextBlock &block) const {
    AttributedString result;
    const auto base = bodyFont(block);
    for (const auto &span : block.spans) {
        TextAttributes attributes;
        attributes.font = span.code && block.kind != TextBlock::Kind::Code ? monospacedFont(base.pointSize() - 1.5)
                          : span.bold                                      ? base.withWeight(FontWeight::Semibold)
                                                                           : base;
        attributes.foregroundColor = style_ == Style::Log ? ink::secondary() : ink::primary();
        ParagraphStyle paragraph;
        paragraph.lineBreakMode = LineBreakMode::WordWrapping;
        paragraph.lineSpacing = style_ == Style::Log || block.kind == TextBlock::Kind::Code ? 1 : 4;
        attributes.paragraphStyle = paragraph;
        result.append(span.text, attributes);
    }
    return result;
}

void TranscriptView::measure(Row &row, double y) const {
    const auto kind = row.block.kind;
    const bool first = y == 0;
    row.before = first                                                             ? 0
                 : kind == TextBlock::Kind::Heading                                ? 8
                 : style_ == Style::Answer && kind != TextBlock::Kind::Code        ? 3
                                                                                   : 0;
    row.y = y + row.before;
    if (kind == TextBlock::Kind::Space) {
        row.height = 7;
        return;
    }
    if (kind == TextBlock::Kind::Rule) {
        row.height = 13;
        return;
    }
    const double width = std::max(40.0, width_ - kScrollerGutter - indent(row.block));
    ruler_->setAttributedText(attributed(row.block));
    row.height = std::ceil(ruler_->sizeThatFits({width, 1e6}).height) + (kind == TextBlock::Kind::Code ? 2 : 0);
}

void TranscriptView::relayout() {
    contentHeight_ = 0;
    for (auto &row : rows_) {
        removeViews(row);
        measure(row, contentHeight_);
        contentHeight_ = row.y + row.height;
    }
}

void TranscriptView::contentDidChange() {
    const auto size = bounds().size;
    if (size.width <= 0 || size.height <= 0) {
        return;
    }
    moving_ = true;
    scroll_->setContentSize({size.width, contentHeight_});
    if (follows_ && !scroll_->isTracking()) {
        scroll_->setContentOffset({0, std::max(0.0, std::ceil(contentHeight_ - size.height))});
    }
    moving_ = false;
    showVisibleRows();
}

void TranscriptView::showVisibleRows() {
    const double top = scroll_->contentOffset().y - kOverscan;
    const double bottom = scroll_->contentOffset().y + bounds().size.height + kOverscan;
    const double width = width_ - kScrollerGutter;
    for (size_t index = 0; index < rows_.size(); ++index) {
        auto &row = rows_[index];
        const bool visible = row.y + row.height >= top && row.y <= bottom;
        const auto kind = row.block.kind;
        if (!visible) {
            removeViews(row);
            continue;
        }
        if (row.label || row.decoration || kind == TextBlock::Kind::Space) {
            continue;
        }
        if (kind == TextBlock::Kind::Rule) {
            row.decoration = makeFill(ink::hairline());
            place(*row.decoration, {0, row.y + 6, width, 1});
            scroll_->addSubview(row.decoration);
            continue;
        }
        if (kind == TextBlock::Kind::Code) {
            // Neighbors join to one plate.
            row.decoration = makeFill(ink::subtle());
            place(*row.decoration, {0, row.y, width, row.height});
            scroll_->addSubview(row.decoration);
        }
        const double x = indent(row.block);
        row.label = std::make_shared<Label>();
        row.label->setUserInteractionEnabled(false);
        row.label->setNumberOfLines(0);
        row.label->setLineBreakMode(LineBreakMode::WordWrapping);
        row.label->setAttributedText(attributed(row.block));
        if (hasErrorRow_ && index + 1 == rows_.size()) {
            auto text = row.block.spans.front().text;
            row.label->setFont(font(13.5, FontWeight::Medium));
            row.label->setTextColor(ink::red());
            row.label->setText(std::move(text));
        }
        place(*row.label, {x, row.y, width - x, row.height});
        scroll_->addSubview(row.label);
        if (!row.block.marker.empty()) {
            row.marker = makeLabel(bodyFont(row.block), ink::muted(), row.block.marker);
            const double line = std::ceil(row.marker->intrinsicContentSize().height);
            place(*row.marker, {x - 18, row.y, 18, std::min(line, row.height)});
            scroll_->addSubview(row.marker);
        }
    }
}

void TranscriptView::removeViews(Row &row) {
    for (const auto &view : {std::static_pointer_cast<View>(row.label), row.decoration,
                             std::static_pointer_cast<View>(row.marker)}) {
        if (view) {
            view->removeFromSuperview();
        }
    }
    row.label.reset();
    row.decoration.reset();
    row.marker.reset();
}

void TranscriptView::truncateRows(size_t count) {
    hasErrorRow_ = false;
    for (size_t index = count; index < rows_.size(); ++index) {
        removeViews(rows_[index]);
    }
    if (rows_.size() > count) {
        rows_.resize(count);
    }
    contentHeight_ = rows_.empty() ? 0 : rows_.back().y + rows_.back().height;
    if (count == 0) {
        lastLine_ = rowsBeforeLastLine_ = 0;
        inCodeBeforeLastLine_ = false;
    }
}

} // namespace os_shell::agent
