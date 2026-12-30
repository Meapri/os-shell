// What happens between a camera frame and a decision: finding the face, reading its pose, and leading a person
// through enrollment. No I/O and no clock of its own, so all of it can be tested.
#pragma once

#include "face_engine.hpp"
#include "ir_camera.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace lumen_id {

// Tries the tone-mapped frame, then a locally equalized one, which finds dim faces. Embeddings are always taken from
// `frame.normalized`. `stats.maxScore` is the better of both.
std::optional<DetectedFace> locateFace(const FaceEngine &engine, const IrFrame &frame, FaceEngine::DetectStats &stats);

// From the five landmarks, in units of the distance between the eyes and corrected for a tilted head.
struct FacePose {
    float yaw = 0.0f;   // 0 is frontal; positive when the person turns to their own left
    float pitch = 0.0f; // where the nose is between eyes (0) and mouth (1); smaller when the chin goes up
};
FacePose estimatePose(const DetectedFace &face);

// Sanity-checks 5-point facial landmark geometry (inter-ocular span, eyes above mouth, nose between eyes and mouth).
bool validFaceGeometry(const DetectedFace &face);

class EnrollGuide {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr int kSteps = 7;
    static constexpr float kMinScore = 0.60f;

    // What to do with a frame, and what to tell the person
    enum class State {
        Dark,      // no lit frames: covered camera
        NoFace,
        Faint,     // something like a face, below the threshold
        TooFar,
        TooNear,
        OffCenter,
        Glare,     // the face is blown out
        Turn,      // the step wants another pose
        Settle,    // good; the last sample was only just taken
        Ready,     // good; take a sample
    };

    explicit EnrollGuide(Clock::time_point now) : stepSince_(now) {}

    State assess(const IrFrame *frame, const std::optional<DetectedFace> &face, float maxScore, Clock::time_point now);

    // Offers the embedding of a Ready frame. Steady: the first sample waits for two frames in a row that agree.
    // A different face than before is refused, and starts over when it stays.
    enum class Offer { Taken, Unsteady, OtherFace, StartedOver };
    Offer offer(const Embedding &embedding, const DetectedFace &face, Clock::time_point now);

    int step() const { return int(samples_.size()); }
    bool finished() const { return step() >= kSteps; }
    std::vector<Embedding> takeSamples() { return std::move(samples_); }

    const char *prompt() const; // of the current step
    static const char *stateName(State state);
    // What helps in this state; the prompt of the step when nothing is wrong
    const char *message(State state) const;

private:
    bool poseReached(const FacePose &pose) const;

    std::vector<Embedding> samples_;
    std::optional<Embedding> candidate_;
    FacePose front_;
    int strangers_ = 0;
    Clock::time_point stepSince_;
};

} // namespace lumen_id
