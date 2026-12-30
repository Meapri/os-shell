// Lumen ID on the lock screen: a glyph above the name, drawn straight onto the wallpaper. It has no body and no writing;
// the line below the password says what it means.
//
//   Scanning        four brackets and a face, standing still
//   FaceDetected    the brackets close in on it, and take on the accent
//   Matched         they close into a ring that tumbles once, opens, and is checked
//   NotRecognized   the face frowns; a click looks again
//   Timeout         the face, in the quieter ink; a click looks again
//
// Every state is one change of shape, after which it stands still. It has a timer only while something moves.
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
    static constexpr double kExtent = 36;            // of the glyph, line and all
    static constexpr double kCanvas = kFaceIdCanvas; // its own size, with the glyph in the middle

    LumenIdPill(uiui::wayland::EventLoop &loop, std::function<void()> onRetry);
    ~LumenIdPill() override;
    void assemble();

    void setPhase(LumenIdPhase phase);
    void setWaitingForDismiss(bool waiting);
    LumenIdPhase phase() const { return phase_; }
    bool isVisible() const { return phase_ != LumenIdPhase::Hidden; }
    bool isRetryable() const {
        return phase_ == LumenIdPhase::NotRecognized || phase_ == LumenIdPhase::Timeout;
    }
    bool isWaitingForDismiss() const { return phase_ == LumenIdPhase::Matched && waitingForDismiss_; }
    bool isActionable() const { return isRetryable() || isWaitingForDismiss(); }
    // The last thing to go when the lock screen opens: fades within `duration`, but not at once
    void dissolve(double duration);
    const std::shared_ptr<LensButton> &button() const { return button_; }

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
    enum Channel { Brackets, Closed, Opened, Face, Frown, Locked, Green, Resting, kChannels };
    // Runs once from 0 to 1
    struct Tween {
        double start = 0, duration = 0; // of the phase's clock; no duration: it is not running
        double at(double time) const;
    };

    void play();
    void tick();
    void at(double time, std::function<void()> cue) { cues_.emplace_back(time, std::move(cue)); }
    bool isMoving() const;
    FaceIdPose pose() const;
    void apply();

    std::shared_ptr<LensButton> button_;
    std::shared_ptr<uiui::ImageView> face_ = std::make_shared<uiui::ImageView>();
    uiui::wayland::Timer timer_;
    std::chrono::steady_clock::time_point ticked_{};
    LumenIdPhase phase_ = LumenIdPhase::Hidden;

    std::array<Spring, kChannels> springs_;
    std::vector<std::pair<double, std::function<void()>>> cues_;
    double time_ = 0; // since the phase began
    Tween tumble_, check_;

    FaceIdPose drawn_;
    double drawnScale_ = 0;
    bool drawnLight_ = false;
    bool waitingForDismiss_ = false;
};

} // namespace os_lock
