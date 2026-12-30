#include "lumen_id_pill.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace os_lock {
namespace {

using namespace std::chrono_literals;
using std::numbers::pi;

constexpr double kGlyph = LumenIdPill::kExtent / 2 - 1; // half of the line lies outside
constexpr double kTarget = 44;                          // what can be clicked
constexpr auto kFrame = std::chrono::nanoseconds(16'666'667);

const uiui::AnimationOptions kFromCurrent(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);

double easeOut(double t, double power) { return 1 - std::pow(1 - t, power); }

// Where it comes from
ipr::Transform3D below() { return ipr::Transform3D::translation(0, 6); }

} // namespace

// ---- Motion ----

void LumenIdPill::Spring::to(double next, double seconds, double dampingRatio) {
    target = next;
    response = seconds;
    damping = dampingRatio;
}

void LumenIdPill::Spring::jump(double next) {
    value = target = next;
    velocity = 0;
}

void LumenIdPill::Spring::step(double seconds) {
    const double omega = 2 * pi / response;
    const int parts = std::max(1, int(std::ceil(seconds * 480)));
    const double part = seconds / parts;
    for (int index = 0; index < parts; ++index) {
        velocity += (omega * omega * (target - value) - 2 * damping * omega * velocity) * part;
        value += velocity * part;
    }
    if (settled()) jump(target);
}

bool LumenIdPill::Spring::settled() const {
    return std::abs(value - target) < 0.002 && std::abs(velocity) < 0.02;
}

double LumenIdPill::Tween::at(double time) const {
    return duration > 0 ? std::clamp((time - start) / duration, 0.0, 1.0) : 0;
}

// ---- The view ----

LumenIdPill::LumenIdPill(uiui::wayland::EventLoop &loop, std::function<void()> onRetry)
    : timer_(loop, [this] { tick(); }) {
    button_ = makeView<LensButton>(buttonStyle({}, 0, 0), std::move(onRetry), LensButton::Feedback::None);
    face_->setContentGravity(ipr::ContentGravity::Center);
    face_->setUserInteractionEnabled(false);
}

LumenIdPill::~LumenIdPill() {
    timer_.stop();
}

void LumenIdPill::assemble() {
    addSubview(button_);
    addSubview(face_);
    setAlpha(0);
    setTransform(below());
    setUserInteractionEnabled(false);
}

void LumenIdPill::setWaitingForDismiss(bool waiting) {
    if (waiting == waitingForDismiss_) return;
    waitingForDismiss_ = waiting;
    setUserInteractionEnabled(isActionable());
    if (!isActionable()) button_->resetFeedback();
}

void LumenIdPill::setPhase(LumenIdPhase phase) {
    if (phase == phase_) return;
    const bool appears = phase_ == LumenIdPhase::Hidden, leaves = phase == LumenIdPhase::Hidden;
    phase_ = phase;
    if (phase_ != LumenIdPhase::Matched) waitingForDismiss_ = false;
    cues_.clear();
    time_ = 0;
    tumble_ = check_ = {};
    setUserInteractionEnabled(isActionable());
    if (!isActionable()) button_->resetFeedback();

    if (leaves) {
        timer_.stop();
        uiui::View::animate(0.11, 0, kFromCurrent, [this] { setAlpha(0); });
        return;
    }
    if (appears) {
        for (auto &spring : springs_) spring.jump(0);
        springs_[Brackets].jump(1);
        springs_[Face].jump(1);
        setTransform(below());
        uiui::View::animate(0.16, 0, kFromCurrent, [this] {
            setAlpha(1);
            setTransform({});
        });
    }
    play();
    apply();
    ticked_ = std::chrono::steady_clock::now();
    timer_.start(kFrame, kFrame);
}

// What every phase looks like, and how it gets there from wherever the last one was
void LumenIdPill::play() {
    auto &s = springs_;
    const bool matched = phase_ == LumenIdPhase::Matched;
    s[Locked].to(phase_ == LumenIdPhase::FaceDetected ? 1 : 0, 0.20);
    s[Frown].to(phase_ == LumenIdPhase::NotRecognized ? 1 : 0, 0.20);
    s[Resting].to(phase_ == LumenIdPhase::Timeout ? 1 : 0, 0.20);
    s[Brackets].to(phase_ == LumenIdPhase::FaceDetected ? 0.90 : 1, 0.24, 0.8);
    s[Closed].to(matched ? 1 : 0, 0.20);
    s[Face].to(matched ? 0 : 1, 0.16);
    if (!matched) {
        s[Green].to(0, 0.20);
        s[Opened].to(0, 0.20);
        return;
    }
    tumble_ = {0, 0.36};
    at(0.07, [this] { springs_[Green].to(1, 0.20); });
    at(0.30, [this] { springs_[Opened].to(1, 0.18); });
    check_ = {0.18, 0.22};
}

void LumenIdPill::dissolve(double duration) {
    uiui::View::animate(duration * 0.6, duration * 0.4, kFromCurrent, [this] { setAlpha(0); });
}

bool LumenIdPill::isMoving() const {
    if (!cues_.empty()) return true;
    for (const auto *tween : {&tumble_, &check_}) {
        if (tween->duration > 0 && tween->at(time_) < 1) return true;
    }
    return std::any_of(springs_.begin(), springs_.end(), [](const Spring &spring) { return !spring.settled(); });
}

void LumenIdPill::tick() {
    const auto now = std::chrono::steady_clock::now();
    // After a pause it goes on where it was
    const double seconds = std::min(std::chrono::duration<double>(now - ticked_).count(), 0.05);
    ticked_ = now;
    time_ += seconds;
    // A cue may add another one
    for (size_t index = 0; index < cues_.size();) {
        if (cues_[index].first > time_) {
            ++index;
            continue;
        }
        const auto cue = std::move(cues_[index].second);
        cues_.erase(cues_.begin() + std::ptrdiff_t(index));
        cue();
    }
    for (auto &spring : springs_) spring.step(seconds);
    if (!isMoving()) timer_.stop();
    apply();
}

FaceIdPose LumenIdPill::pose() const {
    const auto of = [this](Channel channel) { return springs_[channel].value; };
    FaceIdPose pose;
    pose.glyph = kGlyph;
    pose.brackets = of(Brackets);
    pose.closed = of(Closed);
    pose.opened = of(Opened);
    pose.face = std::clamp(of(Face), 0.0, 1.0);
    pose.frown = of(Frown);
    pose.tumble = pi * easeOut(tumble_.at(time_), 2.2);
    pose.locked = of(Locked);
    pose.green = of(Green);
    pose.check = easeOut(check_.at(time_), 2.4);
    pose.resting = of(Resting);
    return pose;
}

void LumenIdPill::apply() {
    if (phase_ == LumenIdPhase::Hidden) return;
    const auto next = pose();
    const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
    const bool light = traitCollection().userInterfaceStyle != uiui::UserInterfaceStyle::Dark;
    const bool fresh = !face_->image() || scale != drawnScale_ || light != drawnLight_;
    if (fresh || next != drawn_) face_->setImage(faceIdImage(next, scale, light));
    drawn_ = next;
    drawnScale_ = scale;
    drawnLight_ = light;
}

void LumenIdPill::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    apply();
}

void LumenIdPill::layoutSubviews() {
    button_->setFrame({(kCanvas - kTarget) / 2, (kCanvas - kTarget) / 2, kTarget, kTarget});
    face_->setFrame({0, 0, kCanvas, kCanvas});
    apply();
}

} // namespace os_lock
