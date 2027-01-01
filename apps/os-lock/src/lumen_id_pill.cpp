#include "lumen_id_pill.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace os_lock {
namespace {

using std::numbers::pi;

constexpr double kGlyph = 18.5, kButtonGlyph = 11.4; // half their extents
constexpr double kButtonInk = 0.86;
constexpr double kTarget = 44;       // what can be clicked
constexpr double kInvisible = 0.1;   // device pixels
constexpr double kShadow = 2;
constexpr float kShadowOpacity = 0.95f;
constexpr auto kFrame = std::chrono::nanoseconds(16'666'667);

const uiui::AnimationOptions kFromCurrent(uiui::AnimationCurve::EaseOut, 1, false, false, false, true);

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

// Where it comes from and goes to: small, and above the edge of the screen
ipr::Transform3D insideCamera() {
    return ipr::concat(ipr::Transform3D::scale(0.34, 0.34), ipr::Transform3D::translation(0, -58));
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
    button_ = PressableView::create(kTarget / 2);
    button_->onPrimary = std::move(onRetry);
    button_->onHover = [this](bool hovered) {
        if (!isVisible() || !isRetryable()) return;
        springs_[Ink].to(hovered ? 1 : kButtonInk, 0.2);
        run();
    };
    face_->setContentGravity(ipr::ContentGravity::Center);
    face_->setUserInteractionEnabled(false);
}

LumenIdPill::~LumenIdPill() {
    timer_.stop();
}

void LumenIdPill::assemble() {
    addSubview(face_);
    addSubview(button_);
    setAlpha(0);
    setTransform(insideCamera());
    setUserInteractionEnabled(false);
}

std::string LumenIdPill::caption() const {
    switch (phase_) {
    case LumenIdPhase::Hidden:
    case LumenIdPhase::Matched: return {};
    case LumenIdPhase::Scanning:
    case LumenIdPhase::FaceDetected: return "Lumen ID 또는 비밀번호 입력";
    case LumenIdPhase::NotRecognized: return "얼굴을 인식하지 못했습니다 · 다시 시도";
    case LumenIdPhase::Timeout: return "비밀번호 입력 또는 Lumen ID 다시 시도";
    }
    return {};
}

void LumenIdPill::setWaitingForDismiss(bool waiting) {
    if (waiting == waitingForDismiss_) return;
    waitingForDismiss_ = waiting;
    setUserInteractionEnabled(isVisible() && isActionable());
    if (!isActionable()) button_->resetInteraction();
}

void LumenIdPill::retract(double duration) {
    if (retracted_) return;
    retracted_ = true;
    timer_.stop();
    cues_.clear();
    setUserInteractionEnabled(false);
    button_->resetInteraction();
    // It can be seen on most of its way
    const uiui::AnimationOptions glide(uiui::AnimationCurve::EaseInOut, 1, false, false, false, true);
    uiui::View::animate(duration, 0, glide, [this] { setTransform(insideCamera()); });
    uiui::View::animate(duration * 0.65, duration * 0.35, glide, [this] { setAlpha(0); });
}

void LumenIdPill::setPhase(LumenIdPhase phase) {
    if (phase == phase_) return;
    const bool appears = !isVisible();
    phase_ = phase;
    if (phase_ != LumenIdPhase::Matched) waitingForDismiss_ = false;
    if (phase_ == LumenIdPhase::Hidden) return retract();
    retracted_ = false;
    cues_.clear();
    time_ = 0;
    tumble_ = check_ = blink_ = {};
    setUserInteractionEnabled(isActionable());
    if (!isActionable()) button_->resetInteraction();
    if (appears) {
        for (auto &spring : springs_) spring.jump(0);
        springs_[Glyph].jump(kGlyph);
        springs_[Brackets].jump(1.22);
        springs_[Ink].jump(1);
        uiui::View::animate(0.20, 0, kFromCurrent, [this] { setAlpha(1); });
        uiui::View::animateSpring(0.52, 0.26, 0, 0, kFromCurrent, [this] { setTransform({}); });
    }
    play();
    run();
}

void LumenIdPill::run() {
    apply();
    if (timer_.isActive()) return;
    ticked_ = std::chrono::steady_clock::now();
    timer_.start(kFrame, kFrame);
}

// What every phase looks like, and how it gets there from wherever the last one was
void LumenIdPill::play() {
    auto &s = springs_;
    s[Ink].to(1, 0.25);
    if (phase_ != LumenIdPhase::Matched) {
        s[Closed].to(0, 0.35);
        s[Green].to(0, 0.25);
    }
    if (!isRetryable()) {
        s[Glyph].to(kGlyph, 0.42, 0.70);
        s[Frown].to(0, 0.3);
    }
    switch (phase_) {
    case LumenIdPhase::Hidden: break;

    case LumenIdPhase::Scanning:
        s[Brackets].to(1, 0.50, 0.62);
        s[Face].to(1, 0.40);
        s[Breathes].to(1, 0.60);
        gaze_ = 0;
        at(0.55, [this] { lookAround(); });
        break;

    case LumenIdPhase::FaceDetected:
        // The lock-on: everything stops looking and closes in at once
        s[Yaw].to(0, 0.20, 0.8);
        s[Pitch].to(0, 0.20, 0.8);
        s[Brackets].to(0.90, 0.26, 0.42);
        s[Face].to(1, 0.20);
        s[Breathes].to(0.45, 0.30);
        break;

    case LumenIdPhase::Matched:
        s[Glyph].to(kGlyph * 11.8 / 10.5, 0.34, 0.62);
        s[Brackets].to(1, 0.24, 0.7);
        s[Closed].to(1, 0.20);
        s[Face].to(0, 0.16);
        s[Yaw].to(0, 0.15);
        s[Pitch].to(0, 0.15);
        s[Breathes].to(0, 0.20);
        tumble_ = {0, 0.36};
        at(0.07, [this] { springs_[Green].to(1, 0.20); });
        check_ = {0.13, 0.22};
        break;

    case LumenIdPhase::NotRecognized:
        s[Brackets].to(1, 0.25);
        s[Face].to(1, 0.15);
        s[Frown].to(1, 0.16);
        s[Breathes].to(0, 0.25);
        shakeHead();
        at(0.72, [this] { shrinkToButton(0.46); });
        break;

    case LumenIdPhase::Timeout: shrinkToButton(0.50); break;
    }
}

void LumenIdPill::shrinkToButton(double response) {
    auto &s = springs_;
    s[Glyph].to(kButtonGlyph, response, 0.78);
    s[Brackets].to(1, response);
    s[Face].to(1, 0.25);
    s[Ink].to(kButtonInk, response);
    s[Yaw].to(0, response);
    s[Pitch].to(0, response);
    s[Frown].to(0, response);
    s[Breathes].to(0, response);
}

// A glance to one side, to the other, up and back: quick movements between longer looks, as eyes do
void LumenIdPill::lookAround() {
    struct Glance {
        double yaw, pitch, hold;
        bool blinks;
    };
    static constexpr std::array<Glance, 6> kGlances{{
        {-0.36, 0.05, 0.72, false}, {0.36, -0.04, 0.78, false}, {0.0, 0.0, 0.70, true},
        {0.26, 0.20, 0.64, false}, {-0.24, -0.22, 0.72, false}, {0.0, 0.0, 0.86, true},
    }};
    const auto &glance = kGlances[gaze_++ % kGlances.size()];
    springs_[Yaw].to(glance.yaw, 0.46, 0.80);
    springs_[Pitch].to(glance.pitch, 0.46, 0.80);
    if (glance.blinks) blink_ = {time_ + 0.16, 0.20};
    at(time_ + glance.hold, [this] { lookAround(); });
}

void LumenIdPill::shakeHead() {
    // It swings, and the face turns the same way
    uiui::View::animate(0.07, 0, kFromCurrent, [this] { setTransform(ipr::Transform3D::translation(-13, 0)); },
                        [weak = weak_from_this()](bool) {
                            const auto view = std::static_pointer_cast<LumenIdPill>(weak.lock());
                            if (!view || !view->isVisible()) return;
                            uiui::View::animate(0.60, 0, 0.17, 0, kFromCurrent, [&] { view->setTransform({}); });
                        });
    springs_[Pitch].to(0, 0.2);
    for (const auto &[time, yaw] : {std::pair{0.0, -0.55}, {0.09, 0.50}, {0.21, -0.38}, {0.33, 0.24}, {0.45, 0.0}}) {
        at(time, [this, yaw] { springs_[Yaw].to(yaw, 0.17, 0.75); });
    }
}

bool LumenIdPill::isMoving() const {
    if (phase_ == LumenIdPhase::Scanning || phase_ == LumenIdPhase::FaceDetected || !cues_.empty()) return true;
    for (const auto *tween : {&tumble_, &check_, &blink_}) {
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
    breath_ = std::remainder(breath_ + seconds * 2 * pi / 2.4, 2 * pi);
    if (!isMoving()) timer_.stop();
    // The breath and the last of a spring move less in a frame than anyone could see: those frames are not drawn. What it comes
    // to rest on always is.
    if (!timer_.isActive() || distance(pose(), drawn_) * drawnScale_ > kInvisible) apply();
}

FaceIdPose LumenIdPill::pose() const {
    const auto of = [this](Channel channel) { return springs_[channel].value; };
    FaceIdPose pose;
    pose.glyph = of(Glyph);
    pose.ink = of(Ink);
    pose.brackets = of(Brackets) + 0.022 * std::sin(breath_) * of(Breathes);
    pose.closed = of(Closed);
    pose.face = std::clamp(of(Face), 0.0, 1.0);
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
    if (!isVisible()) return;
    const auto next = pose();
    const double scale = traitCollection().displayScale > 0 ? traitCollection().displayScale : 1;
    // The green is not far from the brightest folds of the light silk
    addSoftShadow(*face_, kShadow, 0, kShadowOpacity);
    if (!face_->image() || next != drawn_ || scale != drawnScale_) face_->setImage(faceIdImage(next, scale));
    drawn_ = next;
    drawnScale_ = scale;
}

void LumenIdPill::traitCollectionDidChange(const uiui::TraitCollection &previous) {
    View::traitCollectionDidChange(previous);
    apply();
}

void LumenIdPill::layoutSubviews() {
    face_->setFrame({0, 0, kCanvas, kCanvas});
    button_->setFrame({(kCanvas - kTarget) / 2, (kCanvas - kTarget) / 2, kTarget, kTarget});
    apply();
}

} // namespace os_lock
