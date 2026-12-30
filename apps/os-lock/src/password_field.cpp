#include "password_field.hpp"

#include <algorithm>

namespace os_lock {
namespace {

constexpr double kInset = 20, kDot = 8.5, kPitch = 12.4, kButton = 32;
constexpr double kButtonInset = (PasswordField::kHeight - kButton) / 2;

uiui::Color placeholderInk(bool light) {
    return light ? uiui::Color(0, 0, 0, 0.56f) : uiui::Color(1, 1, 1, 0.64f);
}

const uiui::AnimationOptions kFromCurrent(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);

} // namespace

PasswordField::PasswordField(std::function<void()> submit) {
    const auto &content = glass_->contentView();
    placeholder_ = makeLabel(15, uiui::FontWeight::Medium, placeholderInk);
    content->addSubview(placeholder_);

    window_->setClipsToBounds(true);
    window_->setUserInteractionEnabled(false);
    window_->addSubview(strip_);
    content->addSubview(window_);
    for (size_t index = 0; index < dots_.size(); ++index) {
        auto dot = std::make_shared<uiui::View>();
        dot->setBackgroundColor(ink(ShellPalette::inkPrimary));
        dot->layer()->setCornerRadius(kDot / 2);
        dot->setFrame({2 + double(index) * kPitch, (kHeight - kDot) / 2, kDot, kDot});
        dot->setAlpha(0);
        strip_->addSubview(dot);
        dots_[index] = std::move(dot);
    }

    submit_ = PressableView::create(kButton / 2);
    submit_->onPrimary = std::move(submit);
    arrow_ = makeView<SymbolView>("arrow.right", 15, ink(placeholderInk), uiui::ImageSymbolWeight::Bold);
    arrow_->setBox({0, 0, kButton, kButton});
    submit_->addSubview(arrow_);
    content->addSubview(submit_);
    spinner_ = std::make_shared<uiui::ActivityIndicatorView>();
    spinner_->setColor(ink(ShellPalette::inkSecondary));
    spinner_->setUserInteractionEnabled(false);
    content->addSubview(spinner_);
    updateState();
}

void PasswordField::assemble() {
    addSubview(glass_);
}

void PasswordField::updateState() {
    placeholder_->setText(checking_ ? "확인 중..." : "비밀번호 입력");
    placeholder_->setHidden(count_ > 0 && !checking_);
    submit_->setHidden(checking_);
    const bool ready = count_ > 0;
    submit_->setUserInteractionEnabled(ready);
    using uiui::Color;
    if (ready) {
        // White on dark glass, the accent on light glass
        submit_->setFill({
            .rest = ink([](bool light) { return light ? ShellPalette::accent(true) : Color(1, 1, 1, 0.94f); }),
            .hovered = ink([](bool light) { return light ? Color(0.08f, 0.54f, 1) : Color(1, 1, 1, 1); }),
            .pressed = ink([](bool light) { return light ? Color(0, 0.40f, 0.88f) : Color(1, 1, 1, 0.74f); }),
        });
        arrow_->setTintColor(ink([](bool light) { return light ? Color(1, 1, 1) : Color(0.05f, 0.06f, 0.09f); }));
    } else {
        const auto quiet = ink([](bool light) { return light ? Color(0, 0, 0, 0.07f) : Color(1, 1, 1, 0.11f); });
        submit_->setFill({.rest = quiet, .hovered = quiet, .pressed = quiet});
        arrow_->setTintColor(ink(placeholderInk));
    }
}

// The dots all look alike: a strip that is one pitch off and moves back reads as the text scrolling
void PasswordField::slide(double from) {
    uiui::View::performWithoutAnimation([&] { strip_->setTransform(ipr::Transform3D::translation(from, 0)); });
    uiui::View::animateSpring(0.22, 0, 0, 0, kFromCurrent, [this] { strip_->setTransform({}); });
}

void PasswordField::setCharacters(size_t count) {
    if (count == count_) return;
    const size_t before = count_;
    count_ = count;
    const auto shrunk = ipr::Transform3D::scale(0.3, 0.3);
    const auto pop = [&](const std::shared_ptr<uiui::View> &dot) {
        uiui::View::performWithoutAnimation([&] {
            dot->setTransform(shrunk);
            dot->setAlpha(1);
        });
        uiui::View::animateSpring(0.28, 0.42, 0, 0, kFromCurrent, [&] { dot->setTransform({}); });
    };
    const size_t shown = shownDots(), shownBefore = std::min(before, kVisibleDots);
    if (count == before + 1 && before >= kVisibleDots) {
        slide(kPitch);
        pop(dots_.back());
    } else if (count + 1 == before && count >= kVisibleDots) {
        slide(-kPitch);
    } else {
        for (size_t index = shownBefore; index < shown; ++index) pop(dots_[index]);
        uiui::View::animate(0.14, 0, kFromCurrent, [&] {
            for (size_t index = shown; index < shownBefore; ++index) {
                dots_[index]->setAlpha(0);
                dots_[index]->setTransform(shrunk);
            }
        });
    }
    if (shown > 0) {
        // More text to the left
        const double alpha = count > kVisibleDots ? 0.4 : 1;
        uiui::View::performWithoutAnimation([&] { dots_[0]->setAlpha(alpha); });
    }
    if ((before == 0) != (count == 0)) updateState();
}

void PasswordField::setChecking(bool checking) {
    if (checking == checking_) return;
    checking_ = checking;
    if (checking) spinner_->startAnimating();
    else spinner_->stopAnimating();
    updateState();
}

void PasswordField::shake() {
    const uiui::AnimationOptions out(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);
    uiui::View::animate(0.06, 0, out, [this] { setTransform(ipr::Transform3D::translation(-14, 0)); },
                        [weak = weak_from_this()](bool) {
                            const auto view = weak.lock();
                            if (!view) return;
                            // Swings about four times before it rests
                            uiui::View::animate(0.55, 0, 0.17, 0, kFromCurrent, [&] { view->setTransform({}); });
                        });
}

void PasswordField::layoutSubviews() {
    glass_->setFrame({0, 0, kWidth, kHeight});
    const double button = kWidth - kButtonInset - kButton;
    placeholder_->setFrame(snapped({kInset, 0, button - kInset - 8, kHeight}, *this));
    window_->setFrame(snapped({kInset - 2, 0, button - kInset - 4, kHeight}, *this));
    // Its transform may be animating
    strip_->setBounds({0, 0, window_->bounds().size.width, kHeight});
    strip_->setCenter({window_->bounds().size.width / 2, kHeight / 2});
    submit_->setFrame(snapped({button, kButtonInset, kButton, kButton}, *this));
    const auto spinner = spinner_->sizeThatFits({});
    spinner_->setFrame(snapped({button + (kButton - spinner.width) / 2, (kHeight - spinner.height) / 2, spinner.width, spinner.height}, *this));
}

} // namespace os_lock
