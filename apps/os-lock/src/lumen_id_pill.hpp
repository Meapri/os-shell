// Lumen ID on the lock screen: a glyph below the camera, drawn straight onto the wallpaper. It has no body and no writing; the
// line at the foot of the screen says what it means.
//
//   Scanning        comes down from the camera, looks around and blinks
//   FaceDetected    looks ahead, and the brackets close in
//   Matched         the brackets close into a ring that tumbles once, turns green and is checked
//   NotRecognized   frowns, shakes its head and shrinks into a button
//   Timeout         shrinks into the button
//
// It has a timer only while something moves: with Hidden, Matched, NotRecognized and Timeout it comes to rest by itself.
#pragma once

#include "UiUiLinux/EventLoop.h"
#include "face_id_painter.hpp"
#include "lumen_id_client.hpp"
#include "view_helpers.hpp"

#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace os_lock {

class LumenIdPill final : public uiui::View {
public:
    static constexpr double kCanvas = kFaceIdCanvas; // its own size, with the glyph in the middle

    LumenIdPill(uiui::wayland::EventLoop &loop, std::function<void()> onRetry);
    ~LumenIdPill() override;
    void assemble();

    void setPhase(LumenIdPhase phase);
    void setWaitingForDismiss(bool waiting);
    LumenIdPhase phase() const { return phase_; }
    bool isRetryable() const {
        return phase_ == LumenIdPhase::NotRecognized || phase_ == LumenIdPhase::Timeout;
    }
    bool isActionable() const { return isRetryable() || (phase_ == LumenIdPhase::Matched && waitingForDismiss_); }
    // The last thing to go when the lock screen opens: fades within `duration`, but not at once
    void dissolve(double duration);
    const std::shared_ptr<uiui::Button> &button() const { return button_; }

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    struct Spring {
        double value = 0, target = 0, velocity = 0, response = .4, damping = 1;
        void to(double next, double seconds = .4, double dampingRatio = 1);
        void jump(double next);
        void step(double seconds);
        bool settled() const;
    };
    enum Channel {
        Extent, Ink, Brackets, Closed, Face, Yaw, Pitch, Frown, Green, Breathes, // of the picture
        Alpha, Size, X, Y, Pressed,                                              // of the view
        kChannels
    };
    // Runs once from 0 to 1
    struct Tween {
        double start = 0, duration = 0; // of the phase's clock; no duration: it is not running
        double at(double time) const;
    };

    void play();
    void lookAround();
    void shakeHead();
    void becomeButton(double seconds);
    void press();
    void run();
    void tick();
    void at(double time, std::function<void()> cue) { cues_.emplace_back(time, std::move(cue)); }
    bool isMoving() const;
    FaceIdPose pose() const;
    void apply();

    std::shared_ptr<uiui::Button> button_;
    std::shared_ptr<uiui::ImageView> face_ = std::make_shared<uiui::ImageView>();
    uiui::wayland::Timer timer_;
    std::chrono::steady_clock::time_point ticked_{};
    LumenIdPhase phase_ = LumenIdPhase::Hidden;

    std::array<Spring, kChannels> springs_;
    std::vector<std::pair<double, std::function<void()>>> cues_;
    double time_ = 0; // since the phase began
    double breath_ = 0, pressedFor_ = 0;
    size_t gaze_ = 0;
    Tween tumble_, check_, blink_;

    FaceIdPose drawn_;
    double drawnScale_ = 0;
    bool waitingForDismiss_ = false;
};

} // namespace os_lock
