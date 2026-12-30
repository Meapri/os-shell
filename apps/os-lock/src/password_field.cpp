#include "password_field.hpp"

#include <algorithm>
#include <chrono>

namespace os_lock {
namespace {
constexpr double kSubmit = PasswordField::kCapsuleHeight - 8, kHintLine = 18;
} // namespace

PasswordField::PasswordField(uiui::wayland::EventLoop &loop, std::function<void()> submit, std::function<void()> pressHint)
    : progressDelay_(loop, [this] {
          spinner_->startAnimating();
          refresh();
      }) {
    submit_ = makeButton(buttonStyle(uiui::ButtonConfiguration::Style::Filled, "arrow.right", 14, kSubmit / 2), std::move(submit));
    press_ = makeTarget(std::move(pressHint));
    hint_->setNumberOfLines(2);
}

void PasswordField::assemble() {
    dots_->setFont(uiui::Font::systemFont(13, uiui::FontWeight::Medium));
    dots_->setTextColor(inkOn(Surface::Glass));
    dots_->setPlaceholder("비밀번호 입력");
    dots_->setPlaceholderColor(inkOn(Surface::Glass));
    dots_->setContentInsets({});
    dots_->setUserInteractionEnabled(false);
    spinner_->setHidesWhenStopped(true);
    spinner_->setColor(inkOn(Surface::Glass));
    spinner_->stopAnimating();
    for (const std::shared_ptr<uiui::View> &view : std::initializer_list<std::shared_ptr<uiui::View>>{dots_, submit_, spinner_}) {
        content_->addSubview(view);
    }
    glass_->contentView()->addSubview(content_);
    glass_->setHidden(true);
    glass_->setAlpha(0);
    addSubview(glass_);
    addSubview(hint_);
    addSubview(press_);
    refresh();
}

// The capsule grows out of the line, and shrinks into it again
void PasswordField::arrange() {
    const double width = bounds().size.width;
    const double line = std::clamp(hint_->intrinsicContentSize().width + 24, kCapsuleHeight, kCapsule);
    const double glass = open_ ? kCapsule : line;
    place(*glass_, {(width - glass) / 2, 0, glass, kCapsuleHeight});
    // Its content keeps its place in the middle meanwhile
    content_->setFrame({(glass - kCapsule) / 2, 0, kCapsule, kCapsuleHeight});
    const double said = open_ ? kCapsuleHeight + 6 : 2;
    const double height = std::max(kHintLine, hint_->sizeThatFits({width, kHintLine * 2}).height);
    place(*hint_, {0, said, width, height});
    const double reach = std::min(width, hint_->intrinsicContentSize().width + 32);
    place(*press_, {(width - reach) / 2, said - 6, reach, height + 12});
}

void PasswordField::layoutSubviews() {
    dots_->setFrame({18, 0, kCapsule - 18 - kSubmit - 4 - 8, kCapsuleHeight});
    submit_->setFrame({kCapsule - kSubmit - 4, 4, kSubmit, kSubmit});
    spinner_->setFrame({kCapsule - 4 - kSubmit / 2 - 10, kCapsuleHeight / 2 - 10, 20, 20});
    arrange();
}

void PasswordField::morph() {
    const int generation = ++generation_;
    if (open_) glass_->setHidden(false);
    const auto settle = [weak = weak_from_this(), generation](bool) {
        const auto self = std::static_pointer_cast<PasswordField>(weak.lock());
        if (self && !self->open_ && self->generation_ == generation) self->glass_->setHidden(true);
    };
    if (!window()) {
        glass_->setAlpha(open_ ? 1 : 0);
        arrange();
        settle(true);
        return;
    }
    fade(glass_, open_ ? 1 : 0, .16);
    uiui::View::animateSpring(.30, open_ ? .18 : 0, 0, 0, {uiui::AnimationCurve::EaseOut, 1, false, false, false, true},
                              [this] { arrange(); }, settle);
}

void PasswordField::setOpen(bool open) {
    open = open && mode_ == Mode::Entry;
    if (open_ == open) return;
    open_ = open;
    refresh();
    morph();
}

void PasswordField::setCharacters(size_t count) {
    count = std::min(count, kVisibleDots);
    if (count_ == count) return;
    count_ = count;
    std::string dots;
    for (size_t index = 0; index < count_; ++index) dots += "●";
    dots_->setFont(uiui::Font::systemFont(count_ > 0 ? 11 : 13, uiui::FontWeight::Medium));
    dots_->setText(std::move(dots));
    refresh();
}

void PasswordField::setMode(Mode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    if (mode != Mode::Entry) {
        setChecking(false);
        setOpen(false);
    }
    refresh();
}

void PasswordField::setChecking(bool checking) {
    if (checking_ == checking) return;
    checking_ = checking;
    if (checking_) {
        // Most answers are there before anybody could see that they took time
        progressDelay_.start(std::chrono::milliseconds(220));
    } else {
        progressDelay_.stop();
        spinner_->stopAnimating();
    }
    refresh();
}

void PasswordField::setHint(const std::string &text, bool pressable) {
    press_->setHidden(!pressable);
    if (hint_->text() == text) return;
    hint_->setText(text);
    setNeedsLayout();
}

void PasswordField::refresh() {
    const bool busy = spinner_->isAnimating();
    submit_->setHidden(busy);
    submit_->setEnabled(open_ && !checking_);
    glass_->setUserInteractionEnabled(open_);
    dots_->setPlaceholder(busy ? "확인하고 있습니다" : "비밀번호 입력");
}

} // namespace os_lock
