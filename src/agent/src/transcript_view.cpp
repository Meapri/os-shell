#include "transcript_view.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace os_shell::agent {
using namespace uiui;
using Kind = TextBlock::Kind;

namespace {
constexpr double kMaxWidth = 520;
constexpr double kLine = 24, kCodeLine = 20;
constexpr double kMarker = 20;
} // namespace

std::shared_ptr<TranscriptView> TranscriptView::create() {
    auto document = std::make_shared<TranscriptView>();
    document->scroll_ = std::make_shared<ScrollView>();
    quiet(*document->scroll_);
    document->scroll_->setDelegate(document);
    document->ruler_ = makeLabel(font(15, FontWeight::Regular), ink::primary());
    document->ruler_->setNumberOfLines(0);
    return document;
}

void TranscriptView::measure(TextBlock block) {
    if (block.kind == Kind::Space || block.kind == Kind::Rule) {
        // Two blank lines are no wider a pause than one.
        if (!rows_.empty()) bottom_ = std::max(bottom_, rows_.back().y + rows_.back().height + 12);
        return;
    }
    const bool heading = block.kind == Kind::Heading;
    const bool code = block.kind == Kind::Code;
    Row row;
    row.kind = block.kind;
    if (heading && !rows_.empty()) bottom_ = std::max(bottom_, rows_.back().y + rows_.back().height + 20);
    row.y = bottom_;
    row.marker = std::move(block.marker);
    if (code) row.inset = kMarker;
    if (block.kind == Kind::Bullet) row.inset = kMarker * (block.level + 1);
    const bool group = heading && block.level < 3;
    const double size = group ? 18 : heading ? 16 : 15;
    const double leading = group ? 26 : code ? kCodeLine : kLine;
    for (const auto &span : block.spans) {
        TextAttributes attributes;
        attributes.font = span.code ? mono(code ? 13 : size - 1)
                          : font(size, heading || span.bold ? FontWeight::Semibold : FontWeight::Regular);
        attributes.foregroundColor = ink::primary();
        ParagraphStyle style;
        style.minimumLineHeight = leading;
        style.lineBreakMode = code ? LineBreakMode::CharWrapping : LineBreakMode::WordWrapping;
        attributes.paragraphStyle = style;
        row.text.append(span.text, attributes);
    }
    ruler_->setAttributedText(row.text);
    row.height = std::max(leading, std::ceil(ruler_->sizeThatFits({width_ - row.inset, 0}).height));
    bottom_ += row.height + (heading ? 4 : 0);
    rows_.push_back(std::move(row));
}

void TranscriptView::parse() {
    auto it = visible_.lower_bound(stableRows_);
    while (it != visible_.end()) {
        it->second->removeFromSuperview();
        it = visible_.erase(it);
    }
    rows_.resize(stableRows_);
    bottom_ = stableHeight_;
    const std::string_view text = stream_.text();
    bool inFence = stableFence_;
    TextBlock code;
    code.kind = Kind::Code;
    const auto flush = [&] {
        if (code.spans.empty()) return;
        measure(std::move(code));
        code = {};
        code.kind = Kind::Code;
    };
    for (size_t start = stableBytes_; start < text.size();) {
        const size_t end = text.find('\n', start);
        TextBlock block;
        if (parseLine(text.substr(start, end - start), inFence, block)) {
            if (block.kind == Kind::Code) {
                if (!code.spans.empty()) block.spans[0].text.insert(0, "\n");
                code.spans.push_back(std::move(block.spans[0]));
                // Bound the size of individual glyph textures for large listings.
                if (code.spans.size() == 48) flush();
            } else {
                measure(std::move(block));
            }
        } else {
            flush();
        }
        if (end == text.npos) break;
        start = end + 1;
        if (code.spans.empty()) {
            stableBytes_ = start;
            stableHeight_ = bottom_;
            stableRows_ = rows_.size();
            stableFence_ = inFence;
        }
    }
    flush();
}

ViewPtr TranscriptView::materialize(const Row &row) const {
    auto group = place(scroll_, std::make_shared<View>(), {0, row.y, width_, row.height});
    group->setUserInteractionEnabled(false);
    if (!row.marker.empty()) {
        auto marker = InkText::create(font(15), ink::primary(), row.marker);
        place(group, marker, {row.inset - kMarker, 0, kMarker, kLine});
    }
    auto text = InkText::create(font(15, FontWeight::Regular), ink::primary());
    text->setNumberOfLines(0);
    text->setAttributedText(row.text);
    place(group, text, {row.inset, 0, width_ - row.inset, row.height});
    return group;
}

void TranscriptView::tile() {
    const double top = scroll_->contentOffset().y - 48;
    const double end = scroll_->contentOffset().y + scroll_->bounds().size.height + 48;
    auto first = std::lower_bound(rows_.begin(), rows_.end(), top, [](const Row &row, double y) {
        return row.y + row.height < y;
    });
    for (auto it = visible_.begin(); it != visible_.end();) {
        const auto &row = rows_[it->first];
        if (row.y + row.height < top || row.y > end) {
            it->second->removeFromSuperview();
            it = visible_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = first; it != rows_.end() && it->y <= end; ++it) {
        const auto index = size_t(it - rows_.begin());
        if (!visible_.contains(index)) visible_.emplace(index, materialize(*it));
    }
}

void TranscriptView::present(const std::string &id, std::string_view text, ipr::Rect frame) {
    const auto change = stream_.sync(id, text);
    const bool reset = change == StreamText::Change::Replaced || width_ != std::min(kMaxWidth, frame.size.width);
    const auto bottom = scroll_->maximumContentOffset().y;
    const auto y = scroll_->contentOffset().y;
    const bool follow = !scroll_->isDragging() && bottom - y < 8;
    layingOut_ = true;
    scroll_->setFrame(frame);
    if (reset) {
        stableBytes_ = stableRows_ = 0;
        stableHeight_ = 0;
        stableFence_ = false;
    }
    width_ = std::min(kMaxWidth, frame.size.width);
    if (reset || change != StreamText::Change::None) parse();
    scroll_->setContentSize({frame.size.width, height()});
    if (reset) scroll_->setContentOffset(scroll_->minimumContentOffset());
    else if (follow && change == StreamText::Change::Appended)
        scroll_->setContentOffset(scroll_->maximumContentOffset());
    layingOut_ = false;
    tile();
}

void TranscriptView::page(int direction) {
    const double step = std::max(20., scroll_->bounds().size.height - 36);
    const double y = std::clamp(scroll_->contentOffset().y + direction * step,
                                scroll_->minimumContentOffset().y, scroll_->maximumContentOffset().y);
    scroll_->setContentOffset({0, y}, true);
}

void TranscriptView::scrollViewDidScroll(ScrollView &) {
    if (!layingOut_) tile();
}

} // namespace os_shell::agent
