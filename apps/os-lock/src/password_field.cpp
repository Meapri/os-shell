#include "password_field.hpp"

#include <algorithm>
#include <chrono>

namespace os_lock {
namespace {
constexpr double kInset = 20, kSubmit = 40, kSubmitInset = (PasswordField::kHeight - kSubmit) / 2;
constexpr const char *kContinue = "계속하려면 아무 키나 누르세요";
} // namespace

PasswordField::PasswordField(uiui::wayland::EventLoop &loop, std::function<void()> submit, std::function<void()> dismiss)
    : progressDelay_(loop, [this] {
          spinner_->startAnimating();
          refresh();
      }) {
    submit_ = makeView<LensButton>(buttonStyle("arrow.right", 18, kSubmit / 2), std::move(submit));
    dismiss_ = makeView<LensButton>(buttonStyle({}, 0, 0, kContinue, type::group), std::move(dismiss), LensButton::Feedback::None);
    dismiss_->setContentHorizontalAlignment(uiui::ButtonHorizontalAlignment::Left);
}

void PasswordField::assemble() {
    addSubview(glass_);
    const auto content = glass_->contentView();
    content->addSubview(hint_);
    content->addSubview(dots_);
    caret_->setBackgroundColor(tone(onjeom::point));
    caret_->setUserInteractionEnabled(false);
    caret_->layer()->setCornerRadius(1);
    content->addSubview(caret_);
    content->addSubview(submit_);
    spinner_->setHidesWhenStopped(true);
    spinner_->setColor(tone(onjeom::ink));
    spinner_->stopAnimating();
    content->addSubview(spinner_);
    addSubview(dismiss_);
    refresh();
}

void PasswordField::layoutSubviews() {
    const auto [w, h] = bounds().size;
    glass_->setFrame(bounds());
    const double end = w - kSubmitInset - kSubmit, room = end - kInset - 8;
    dots_->setFrame(snapped({kInset, 0, room, h}, *this));
    const double pen = count_ > 0 ? std::min(dots_->width(), room) + 2 : 0;
    caret_->setFrame(snapped({kInset + pen, h / 2 - 10, 2, 20}, *this));
    hint_->setFrame(snapped({kInset + 7, 0, room - 7, h}, *this));
    submit_->setFrame(snapped({end, kSubmitInset, kSubmit, kSubmit}, *this));
    spinner_->setFrame(snapped({end + kSubmit / 2 - 10, h / 2 - 10, 20, 20}, *this));
    // Its ink begins where the name's does, and all of its line can be clicked
    const double bearing = inkExtent(kContinue, type::group, std::max(1., traitCollection().displayScale)).left;
    dismiss_->setFrame(snapped({-bearing, 0, w, h}, *this));
}

void PasswordField::setCharacters(size_t count) {
    count = std::min(count, kVisibleDots);
    if (count_ == count) return;
    count_ = count;
    std::string bullets;
    for (size_t index = 0; index < count_; ++index) bullets += "•";
    dots_->setText(std::move(bullets));
    refresh();
}

void PasswordField::setMode(Mode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    submit_->resetFeedback();
    if (mode != Mode::Entry) setChecking(false);
    setUserInteractionEnabled(mode != Mode::Hidden);
    fade(glass_, mode == Mode::Entry ? 1 : 0, .16);
    dismiss_->setAlpha(0);
    if (mode == Mode::WaitForKey) fade(dismiss_, 1, .16);
    refresh();
}

void PasswordField::setChecking(bool checking) {
    if (checking_ == checking) return;
    checking_ = checking;
    if (checking_) {
        submit_->resetFeedback();
        // Most answers are there before anybody could see that they took time
        progressDelay_.start(std::chrono::milliseconds(220));
    } else {
        progressDelay_.stop();
        spinner_->stopAnimating();
    }
    refresh();
}

void PasswordField::refresh() {
    const bool waiting = mode_ == Mode::WaitForKey, busy = spinner_->isAnimating();
    dismiss_->setHidden(!waiting);
    submit_->setHidden(busy);
    submit_->setEnabled(!checking_ && mode_ == Mode::Entry);
    // Filled once there is something to hand over
    const bool ready = count_ > 0 && !checking_;
    submit_->setFill(ready ? std::optional<Role>(onjeom::solid) : std::nullopt);
    auto style = *submit_->configuration();
    style.foregroundColor = tone(ready ? onjeom::onSolid : onjeom::ink);
    submit_->setConfiguration(std::move(style));
    hint_->setText(busy ? "확인하고 있습니다" : "비밀번호 입력");
    hint_->setHidden(count_ > 0);
    dots_->setHidden(count_ == 0);
    caret_->setHidden(checking_);
    setNeedsLayout();
}

} // namespace os_lock
