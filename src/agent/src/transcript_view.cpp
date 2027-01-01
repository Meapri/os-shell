#include "transcript_view.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace os_shell::agent {
using namespace uiui;
using Kind = TextBlock::Kind;

namespace {
constexpr double kMaxWidth = 540;
constexpr double kInset = 10;  // above and below everything
constexpr double kAbove = 15;  // between the introduction and the answer
constexpr double kBelow = 18;  // between the answer and its buttons
constexpr double kBullet = 17; // of indentation
constexpr double kCodeSize = 12, kCodeLine = 17;

// Between two lines of the answer that follow each other directly.
double gap(Kind before, Kind after) {
    if (before == Kind::Code && after == Kind::Code) return 4;
    if (before == Kind::Code || after == Kind::Code || after == Kind::Heading) return 17;
    return before == Kind::Heading ? 7 : 4;
}
} // namespace

std::shared_ptr<TranscriptView> TranscriptView::create() {
    auto document = std::make_shared<TranscriptView>();
    document->scroll_ = makeScroll();
    document->fade_ = Fade::around(document->scroll_);
    document->scroll_->setDelegate(document);
    document->header_ = place(document->scroll_, std::make_shared<View>());
    document->footer_ = place(document->scroll_, std::make_shared<View>());
    document->ruler_ = makeLabel(font(13));
    document->ruler_->setNumberOfLines(0);
    return document;
}

void TranscriptView::measure(TextBlock block, const std::optional<CodeLine> &code) {
    if (block.kind == Kind::Space || block.kind == Kind::Rule) {
        // Two blank lines are no wider a pause than one.
        state_.pause = 10;
        return;
    }
    const bool heading = block.kind == Kind::Heading;
    Row row;
    row.kind = block.kind;
    row.marker = std::move(block.marker);
    const auto append = [&](std::string text, Font face, LineBreakMode breaks) {
        TextAttributes attributes;
        attributes.font = std::move(face);
        attributes.foregroundColor = code && !row.strong ? ink::sub() : ink::primary();
        ParagraphStyle style;
        style.lineBreakMode = breaks;
        if (code) style.minimumLineHeight = kCodeLine;
        attributes.paragraphStyle = style;
        row.text.append(std::move(text), attributes);
    };
    if (code) {
        row.strong = code->sign == "+";
        row.marker = code->number;
        row.sign = code->sign;
        // Told apart by its face, and in a diff by its numbers. No box.
        const double digit = kCodeSize * .6;
        if (state_.listing.digits) row.signX = std::max(17., digit * double(state_.listing.digits) + 4);
        if (state_.listing.diff) row.inset = row.signX + 15;
        append(code->text, mono(kCodeSize, row.strong), LineBreakMode::CharWrapping);
    } else {
        if (block.kind == Kind::Bullet) row.inset = kBullet * (block.level + 1);
        const double size = heading && block.level < 3 ? 14.5 : 13;
        for (auto &span : block.spans)
            append(std::move(span.text), span.code ? mono(size - 1, span.bold)
                                                   : font(size, heading || span.bold ? FontWeight::Semibold : FontWeight::Medium),
                   LineBreakMode::WordWrapping);
    }
    if (!rows_.empty()) state_.bottom += std::max(state_.pause, gap(rows_.back().kind, row.kind));
    state_.pause = 0;
    row.y = state_.bottom;
    ruler_->setAttributedText(row.text);
    row.height = std::max(code ? kCodeLine : 16, heightOf(ruler_, width_ - row.inset));
    state_.bottom += row.height;
    rows_.push_back(std::move(row));
}

void TranscriptView::clear(size_t from) {
    for (auto it = visible_.lower_bound(from); it != visible_.end(); it = visible_.erase(it)) it->second->removeFromSuperview();
}

void TranscriptView::parse() {
    clear(stable_.rows);
    rows_.resize(stable_.rows);
    state_ = stable_;
    const std::string_view text = stream_.text();
    for (size_t start = stable_.bytes; start < text.size();) {
        const size_t end = text.find('\n', start);
        const auto line = text.substr(start, end - start);
        TextBlock block;
        if (!parseLine(line, state_.inFence, block)) {
            state_.listing = state_.inFence ? openListing(line) : Listing{};
            state_.pause = 17;
        } else if (block.kind != Kind::Code) {
            measure(std::move(block), std::nullopt);
        } else if (const auto code = readCode(block.spans[0].text, state_.listing)) {
            measure(std::move(block), code);
        }
        if (end == text.npos) break;
        start = end + 1;
        state_.bytes = start;
        state_.rows = rows_.size();
        stable_ = state_;
    }
}

double TranscriptView::textTop() const { return kInset + around_.header + (around_.header > 0 ? kAbove : 0); }

double TranscriptView::contentHeight() const {
    double height = kInset + around_.header;
    if (!rows_.empty()) height = textTop() + state_.bottom;
    if (around_.footer > 0) height += (rows_.empty() ? kAbove : kBelow) + around_.footer;
    return height + kInset;
}

ViewPtr TranscriptView::materialize(const Row &row) const {
    auto group = place(scroll_, std::make_shared<View>(), {kBleed, textTop() + row.y, width_, row.height});
    group->setUserInteractionEnabled(false);
    const bool code = row.kind == Kind::Code;
    // On the baseline of the line it belongs to.
    const auto aside = [&](const std::string &text, double x, double width) {
        if (text.empty()) return;
        TextAttributes attributes;
        attributes.font = code ? mono(kCodeSize, row.strong) : font(13);
        attributes.foregroundColor = code && !row.strong ? ink::sub() : ink::primary();
        ParagraphStyle style;
        if (code) style.minimumLineHeight = kCodeLine;
        attributes.paragraphStyle = style;
        auto label = makeLabel(*attributes.font);
        label->setAttributedText(AttributedString(text, attributes));
        place(group, label, {x, 0, width, heightOf(label, width)});
    };
    aside(row.marker, code ? 0 : row.inset - kBullet, code ? row.signX : kBullet);
    aside(row.sign, row.signX, 12);
    auto text = makeLabel(font(13));
    text->setNumberOfLines(0);
    text->setAttributedText(row.text);
    place(group, text, {row.inset, 0, width_ - row.inset, row.height});
    return group;
}

void TranscriptView::tile() {
    fade_->update();
    const double top = scroll_->contentOffset().y - 48 - textTop();
    const double end = scroll_->contentOffset().y + scroll_->bounds().size.height + 48 - textTop();
    for (auto it = visible_.begin(); it != visible_.end();) {
        const auto &row = rows_[it->first];
        if (row.y + row.height < top || row.y > end) {
            it->second->removeFromSuperview();
            it = visible_.erase(it);
        } else {
            ++it;
        }
    }
    const auto first = std::lower_bound(rows_.begin(), rows_.end(), top, [](const Row &row, double y) {
        return row.y + row.height < y;
    });
    for (auto it = first; it != rows_.end() && it->y <= end; ++it) {
        const auto index = size_t(it - rows_.begin());
        if (!visible_.contains(index)) visible_.emplace(index, materialize(*it));
    }
}

void TranscriptView::present(const std::string &id, std::string_view text, ipr::Rect frame, Heights around) {
    const bool other = id != stream_.key();
    const auto change = stream_.sync(id, text);
    const double width = std::min(kMaxWidth, frame.size.width);
    const bool reset = change == StreamText::Change::Replaced || width_ != width;
    const bool follow = !scroll_->isDragging() && scroll_->maximumContentOffset().y - scroll_->contentOffset().y < 8;
    layingOut_ = true;
    fade_->setFrame({frame.origin.x - kBleed, frame.origin.y, frame.size.width + 2 * kBleed, frame.size.height});
    scroll_->setFrame(fade_->bounds());
    width_ = width;
    if (around_.header != around.header) clear(0);
    around_ = around;
    if (reset) stable_ = {};
    if (reset || change != StreamText::Change::None) parse();
    const double height = contentHeight();
    header_->setFrame({kBleed, kInset, frame.size.width, around.header});
    footer_->setFrame({kBleed, height - kInset - around.footer, frame.size.width, around.footer});
    scroll_->setContentSize({frame.size.width + 2 * kBleed, height});
    if (other) scroll_->setContentOffset(scroll_->minimumContentOffset());
    else if (follow && change == StreamText::Change::Appended) scroll_->setContentOffset(scroll_->maximumContentOffset());
    else if (scroll_->contentOffset().y > scroll_->maximumContentOffset().y)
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
