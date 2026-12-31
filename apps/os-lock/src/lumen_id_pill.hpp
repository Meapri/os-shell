// Lumen ID on the lock screen: a glyph below the camera, drawn straight onto the wallpaper. There is no glass around it and no
// writing on it. What can be said is said by the caption below the password field.
//
//   Scanning        comes down from the camera's edge, looks around and blinks
//   FaceDetected    looks straight ahead, and the brackets close in on the face
//   Matched         the brackets round into a ring, which tumbles once, turns emerald and is checked. `retract` takes it back up
//   NotRecognized   it shakes its head, and shrinks to a small button that tries again
//   Timeout         the small button
//   Hidden          back up into the camera's edge
//
// It has a timer only while something moves. Hidden, retracted, or resting as the button, it never wakes up.
#pragma once

#include "UiUiLinux/EventLoop.h"
#include "face_id_painter.hpp"
#include "lumen_id_client.hpp"
#include "view_helpers.hpp"

#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace os_lock {

class LumenIdPill final : public uiui::View {
public:
    static constexpr double kEdge = 68;              // the room it has, up to 14 points from the top
    static constexpr double kCanvas = kFaceIdCanvas; // its own size, with the glyph in the middle
    static constexpr double kRetract = 0.28;         // seconds

    LumenIdPill(uiui::wayland::EventLoop &loop, std::function<void()> onRetry);
    ~LumenIdPill() override;
    void assemble();

    void setPhase(LumenIdPhase phase);
    void setWaitingForDismiss(bool waiting);
    LumenIdPhase phase() const { return phase_; }
    bool isVisible() const { return phase_ != LumenIdPhase::Hidden && !retracted_; }
    bool isRetryable() const {
        return phase_ == LumenIdPhase::NotRecognized || phase_ == LumenIdPhase::Timeout;
    }
    bool isWaitingForDismiss() const { return phase_ == LumenIdPhase::Matched && waitingForDismiss_; }
    bool isActionable() const { return isRetryable() || isWaitingForDismiss(); }
    // The line below the password field. Empty when the picture says it all.
    std::string caption() const;
    // Glides back up into the camera's edge and is gone, whatever it shows. The next phase brings it down again.
    void retract(double duration = kRetract);
    const std::shared_ptr<PressableView> &button() const { return button_; }

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    struct Spring {
        double value = 0, target = 0, velocity = 0, response = 0.4, damping = 1;
        void to(double next, double seconds = 0.4, double dampingRatio = 1);
        void jump(double next);
        void step(double seconds);
        bool settled() const;
    };
    enum Channel { Glyph, Ink, Brackets, Closed, Face, Yaw, Pitch, Frown, Green, Breathes, kChannels };
    // Runs once from 0 to 1
    struct Tween {
        double start = 0, duration = 0; // of the phase's clock; no duration: it is not running
        double at(double time) const;
    };

    void play();
    void run();
    void tick();
    void at(double time, std::function<void()> cue) { cues_.emplace_back(time, std::move(cue)); }
    void lookAround();
    void shrinkToButton(double response);
    void shakeHead();
    bool isMoving() const;
    FaceIdPose pose() const;
    void apply();

    std::shared_ptr<PressableView> button_;
    std::shared_ptr<uiui::ImageView> face_ = std::make_shared<uiui::ImageView>();
    uiui::wayland::Timer timer_;
    std::chrono::steady_clock::time_point ticked_{};
    LumenIdPhase phase_ = LumenIdPhase::Hidden;

    std::array<Spring, kChannels> springs_;
    std::vector<std::pair<double, std::function<void()>>> cues_;
    double time_ = 0; // since the phase began
    double breath_ = 0;
    size_t gaze_ = 0;
    Tween tumble_, check_, blink_;

    FaceIdPose drawn_;
    double drawnScale_ = 0;
    bool drawnLight_ = false;
    bool waitingForDismiss_ = false, retracted_ = false;
};

} // namespace os_lock
