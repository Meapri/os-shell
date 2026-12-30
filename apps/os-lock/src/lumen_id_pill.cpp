#include "lumen_id_pill.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace os_lock {
namespace {

using std::numbers::pi;

constexpr double kGlyph = 18.5, kButtonGlyph = 11.4; // half their extents
constexpr double kTarget = 44;                       // what can be clicked
constexpr double kBreath = 2.4;                      // seconds
constexpr auto kFrame = std::chrono::nanoseconds(16'666'667);

const uiui::AnimationOptions kFromCurrent(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);

constexpr double kVisible = .1;                      // device pixels

double easeOut(double t, double power) { return 1 - std::pow(1 - t, power); }

// How far, in points, anything in the glyph has moved between the two at most. All but its size is relative to that.
double distance(const FaceIdPose &a, const FaceIdPose &b) {
    double most = 0;
    for (const auto part : {&FaceIdPose::ink, &FaceIdPose::brackets, &FaceIdPose::closed, &FaceIdPose::face, &FaceIdPose::yaw,
                            &FaceIdPose::pitch, &FaceIdPose::blink, &FaceIdPose::frown, &FaceIdPose::tumble, &FaceIdPose::green,
                            &FaceIdPose::check}) {
        most = std::max(most, std::abs(a.*part - b.*part));
    }
    return std::max(most * std::max(a.glyph, b.glyph), std::abs(a.glyph - b.glyph));
}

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
    const int parts = std::max(1, int(std::ceil(seconds * 960)));
    const double part = seconds / parts;
    for (int index = 0; index < parts; ++index) {
        velocity += (omega * omega * (target - value) - 2 * damping * omega * velocity) * part;
        value += velocity * part;
    }
    if (settled()) jump(target);
}

bool LumenIdPill::Spring::settled() const {
    return std::abs(value - target) < .002 && std::abs(velocity) < .02;
}

double LumenIdPill::Tween::at(double time) const {
    return duration > 0 ? std::clamp((time - start) / duration, 0., 1.) : 0;
}

// ---- The view ----

LumenIdPill::LumenIdPill(uiui::wayland::EventLoop &loop, std::function<void()> onRetry)
    : timer_(loop, [this] { tick(); }) {
    button_ = makeTarget([this, retry = std::move(onRetry)] {
        press();
        if (retry) retry();
    });
    face_->setContentGravity(ipr::ContentGravity::Center);
    face_->setUserInteractionEnabled(false);
    springs_[Pressed].jump(1);
}

LumenIdPill::~LumenIdPill() {
    timer_.stop();
}

void LumenIdPill::assemble() {
    castShadow(*face_);
    face_->setAlpha(0);
    addSubview(face_);
    addSubview(button_);
    setUserInteractionEnabled(false);
}

void LumenIdPill::setWaitingForDismiss(bool waiting) {
    waitingForDismiss_ = waiting;
    setUserInteractionEnabled(isActionable());
}

void LumenIdPill::setPhase(LumenIdPhase phase) {
    if (phase == phase_) return;
    const bool appears = phase_ == LumenIdPhase::Hidden;
    phase_ = phase;
    if (phase_ != LumenIdPhase::Matched) waitingForDismiss_ = false;
    cues_.clear();
    time_ = 0;
    tumble_ = check_ = blink_ = {};
    setUserInteractionEnabled(isActionable());

    if (phase_ == LumenIdPhase::Hidden) {
        timer_.stop();
        uiui::View::animate(.11, 0, kFromCurrent, [this] { face_->setAlpha(0); });
        return;
    }
    if (appears) { // small, and up at the camera
        for (auto &spring : springs_) spring.jump(0);
        springs_[Pressed].jump(1);
        springs_[Extent].jump(kGlyph);
        springs_[Brackets].jump(1.22);
        springs_[Ink].jump(1);
        springs_[Size].jump(.34);
        springs_[Y].jump(-58);
        springs_[Alpha].to(1, .20);
        springs_[Size].to(1, .52, .74);
        springs_[Y].to(0, .52, .74);
    }
    play();
    run();
}

// What every phase looks like, and how it gets there from wherever the last one was
void LumenIdPill::play() {
    auto &s = springs_;
    s[Ink].to(1, .25);
    if (phase_ != LumenIdPhase::Matched) {
        s[Closed].to(0, .35);
        s[Green].to(0, .25);
    }
    if (phase_ != LumenIdPhase::NotRecognized) {
        s[Extent].to(kGlyph, .42, .70);
        s[Frown].to(0, .3);
    }
    switch (phase_) {
    case LumenIdPhase::Hidden: break;
    case LumenIdPhase::Scanning:
        s[Brackets].to(1, .50, .62);
        s[Face].to(1, .40);
        s[Breathes].to(1, .60);
        gaze_ = 0;
        at(.55, [this] { lookAround(); });
        break;
    case LumenIdPhase::FaceDetected: // everything stops looking and closes in at once
        s[Yaw].to(0, .20, .8);
        s[Pitch].to(0, .20, .8);
        s[Brackets].to(.90, .26, .42);
        s[Face].to(1, .20);
        s[Breathes].to(.45, .30);
        break;
    case LumenIdPhase::Matched:
        s[Extent].to(kGlyph * 11.8 / 10.5, .34, .62);
        s[Brackets].to(1, .24, .7);
        s[Closed].to(1, .20);
        s[Face].to(0, .16);
        s[Yaw].to(0, .15);
        s[Pitch].to(0, .15);
        s[Breathes].to(0, .20);
        tumble_ = {0, .36};
        check_ = {.13, .22};
        at(.07, [this] { springs_[Green].to(1, .20); });
        break;
    case LumenIdPhase::NotRecognized:
        s[Brackets].to(1, .25);
        s[Face].to(1, .15);
        s[Frown].to(1, .16);
        shakeHead();
        at(.72, [this] { becomeButton(.46); });
        s[Breathes].to(0, .25);
        break;
    case LumenIdPhase::Timeout:
        s[Breathes].to(0, .25);
        becomeButton(.50);
        break;
    }
}

void LumenIdPill::lookAround() {
    struct Glance {
        double yaw, pitch, hold;
        bool blinks;
    };
    static constexpr std::array<Glance, 6> kGlances{{
        {-.36, .05, .72, false}, {.36, -.04, .78, false}, {0, 0, .70, true},
        {.26, .20, .64, false}, {-.24, -.22, .72, false}, {0, 0, .86, true},
    }};
    const auto &glance = kGlances[gaze_++ % kGlances.size()];
    springs_[Yaw].to(glance.yaw, .46, .80);
    springs_[Pitch].to(glance.pitch, .46, .80);
    if (glance.blinks) blink_ = {time_ + .16, .20};
    at(time_ + glance.hold, [this] { lookAround(); });
}

void LumenIdPill::shakeHead() {
    springs_[X].to(-13, .07);
    springs_[Pitch].to(0, .2);
    at(.07, [this] { springs_[X].to(0, .092, .17); });
    for (const auto &[time, yaw] : {std::pair{0., -.55}, {.09, .50}, {.21, -.38}, {.33, .24}, {.45, 0.}}) {
        at(time, [this, yaw] { springs_[Yaw].to(yaw, .17, .75); });
    }
}

void LumenIdPill::becomeButton(double seconds) {
    auto &s = springs_;
    s[Extent].to(kButtonGlyph, seconds, .78);
    s[Brackets].to(1, seconds);
    s[Face].to(1, .25);
    s[Ink].to(.86, seconds);
    for (const auto channel : {Yaw, Pitch, Frown}) s[channel].to(0, seconds);
}

void LumenIdPill::press() {
    pressedFor_ = .12;
    springs_[Pressed].to(.84, .16);
    run();
}

void LumenIdPill::dissolve(double duration) {
    uiui::View::animate(duration * .6, duration * .4, kFromCurrent, [this] { setAlpha(0); });
}

void LumenIdPill::run() {
    apply();
    if (timer_.isActive()) return;
    ticked_ = std::chrono::steady_clock::now();
    timer_.start(kFrame, kFrame);
}

bool LumenIdPill::isMoving() const {
    if (!cues_.empty() || pressedFor_ > 0 || springs_[Breathes].target > 0) return true;
    for (const auto *tween : {&tumble_, &check_, &blink_}) {
        if (tween->duration > 0 && tween->at(time_) < 1) return true;
    }
    return std::any_of(springs_.begin(), springs_.end(), [](const Spring &spring) { return !spring.settled(); });
}

void LumenIdPill::tick() {
    const auto now = std::chrono::steady_clock::now();
    // After a pause it goes on where it was
    const double seconds = std::min(std::chrono::duration<double>(now - ticked_).count(), .05);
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
    if (pressedFor_ > 0 && (pressedFor_ -= seconds) <= 0) springs_[Pressed].to(1, .16);
    for (auto &spring : springs_) spring.step(seconds);
    breath_ = std::fmod(breath_ + seconds * 2 * pi / kBreath, 2 * pi);
    if (!isMoving()) timer_.stop();
    // The breath and the last of a spring move less in a frame than anyone could see: those frames are not drawn. What it comes
    // to rest on always is.
    const bool isStill = std::all_of(springs_.begin() + Alpha, springs_.end(), [](const Spring &spring) { return spring.settled(); });
    if (!timer_.isActive() || !isStill || distance(pose(), drawn_) * drawnScale_ > kVisible) apply();
}

FaceIdPose LumenIdPill::pose() const {
    const auto of = [this](Channel channel) { return springs_[channel].value; };
    FaceIdPose pose;
    pose.glyph = of(Extent);
    pose.ink = of(Ink);
    pose.brackets = of(Brackets) + .022 * std::sin(breath_) * of(Breathes);
    pose.closed = of(Closed);
    pose.face = std::clamp(of(Face), 0., 1.);
    pose.yaw = of(Yaw);
    pose.pitch = of(Pitch);
    pose.blink = std::sin(pi * blink_.at(time_));
    pose.frown = of(Frown);
    pose.tumble = pi * easeOut(tumble_.at(time_), 2.2);
    pose.green = of(Green);
    pose.check = easeOut(check_.at(time_), 2.4);
    return pose;
}

void LumenIdPill::apply() {
    if (phase_ == LumenIdPhase::Hidden) return;
    const double size = springs_[Size].value * springs_[Pressed].value;
    face_->setAlpha(float(std::clamp(springs_[Alpha].value, 0., 1.)));
    face_->setTransform(concat(ipr::Transform3D::scale(size, size), ipr::Transform3D::translation(springs_[X].value, springs_[Y].value)));

    const auto next = pose();
    const double scale = std::max(1., traitCollection().displayScale);
    if (!face_->image() || next != drawn_ || scale != drawnScale_) face_->setImage(faceIdImage(next, scale));
    drawn_ = next;
    drawnScale_ = scale;
}

void LumenIdPill::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    apply();
}

void LumenIdPill::layoutSubviews() {
    place(*button_, {(kCanvas - kTarget) / 2, (kCanvas - kTarget) / 2, kTarget, kTarget});
    place(*face_, {0, 0, kCanvas, kCanvas});
    apply();
}

} // namespace os_lock
