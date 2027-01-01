#include "face_scan.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace lumen_id {
namespace {

using namespace std::chrono_literals;

constexpr float kFaint = 0.38f;       // above what empty scenes reach
constexpr float kMinSide = 0.18f;     // of the frame (allows slightly farther laptop distance)
constexpr float kMaxSide = 0.92f;
constexpr float kMaxOffset = 0.36f;   // wider off-center tolerance
constexpr double kMaxGlare = 0.32;    // blown-out share of the face
constexpr float kTurn = 0.14f;        // moderate yaw against the frontal sample
constexpr float kSteepTurn = 0.24f;   // wide-angle yaw for steep side coverage
constexpr float kLift = 0.055f;       // chin up against frontal pitch
constexpr float kDip = 0.055f;        // chin down against frontal pitch
constexpr float kFrontal = 0.22f;     // most yaw for the frontal anchor
constexpr auto kSettle = 320ms;       // crisp settle between samples
constexpr auto kPosePatience = 4s;    // fallback if a pose cannot be held
constexpr float kSteady = 0.55f;
constexpr float kSamePerson = 0.40f;       // frontal & moderate turns
constexpr float kSamePersonSteep = 0.34f;  // steep wide-angle yaw/pitch still blocks strangers
constexpr int kStrangerFrames = 12;

constexpr std::array<const char *, EnrollGuide::kSteps> kPrompts = {
    "카메라 정면을 바라봐 주세요",
    "고개를 왼쪽으로 돌려보세요",
    "고개를 오른쪽으로 돌려보세요",
    "턱을 살짝 들어 보세요",
    "턱을 살짝 당겨 아래를 바라보세요",
    "왼쪽 대각선으로 조금 더 돌려보세요",
    "오른쪽 대각선으로 조금 더 돌려보세요",
};

// Share of blown-out pixels in the inner part of the face
double glareOf(const IrFrame &frame, const DetectedFace &face) {
    const auto within = [](float value, uint32_t limit) { return int(std::clamp(value, 0.0f, float(limit))); };
    const int x0 = within(face.x + face.width * 0.15f, frame.width), x1 = within(face.x + face.width * 0.85f, frame.width);
    const int y0 = within(face.y + face.height * 0.15f, frame.height), y1 = within(face.y + face.height * 0.90f, frame.height);
    if (x1 <= x0 || y1 <= y0) return 0.0;
    int blown = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) blown += frame.raw[size_t(y) * frame.width + size_t(x)] >= 253;
    }
    return double(blown) / double((x1 - x0) * (y1 - y0));
}

} // namespace

std::optional<DetectedFace> locateFace(const FaceEngine &engine, const IrFrame &frame, FaceEngine::DetectStats &stats) {
    auto face = engine.detectFace(frame.normalized.data(), frame.width, frame.height, &stats);
    if (face || !stats.error.empty()) return face;
    const auto equalized = equalizeLocalContrast(frame.raw.data(), frame.width, frame.height);
    FaceEngine::DetectStats second;
    face = engine.detectFace(equalized.data(), frame.width, frame.height, &second);
    stats.maxScore = std::max(stats.maxScore, second.maxScore);
    stats.error = second.error;
    return face;
}

FacePose estimatePose(const DetectedFace &face) {
    const auto &[rightEye, leftEye, nose, rightMouth, leftMouth] = face.landmarks;
    const float dx = leftEye.x - rightEye.x, dy = leftEye.y - rightEye.y;
    const float eyes = std::hypot(dx, dy);
    if (eyes < 1.0f) return {};
    const float ux = dx / eyes, uy = dy / eyes; // along the eyes; (-uy, ux) points down the face
    const float ex = (leftEye.x + rightEye.x) / 2, ey = (leftEye.y + rightEye.y) / 2;
    const float mx = (leftMouth.x + rightMouth.x) / 2, my = (leftMouth.y + rightMouth.y) / 2;
    const auto across = [&](float x, float y) { return (x - ex) * ux + (y - ey) * uy; };
    const auto down = [&](float x, float y) { return -(x - ex) * uy + (y - ey) * ux; };

    FacePose pose;
    pose.yaw = across(nose.x, nose.y) / eyes;
    const float mouth = down(mx, my);
    pose.pitch = mouth > 1.0f ? down(nose.x, nose.y) / mouth : 0.5f;
    return pose;
}

bool validFaceGeometry(const DetectedFace &face) {
    const auto &[rightEye, leftEye, nose, rightMouth, leftMouth] = face.landmarks;
    const float dx = leftEye.x - rightEye.x, dy = leftEye.y - rightEye.y;
    const float eyes = std::hypot(dx, dy);
    if (eyes < 14.0f) return false;
    const float ux = dx / eyes, uy = dy / eyes;
    const float ex = (leftEye.x + rightEye.x) * 0.5f, ey = (leftEye.y + rightEye.y) * 0.5f;
    const float mx = (leftMouth.x + rightMouth.x) * 0.5f, my = (leftMouth.y + rightMouth.y) * 0.5f;
    const auto down = [&](float x, float y) { return -(x - ex) * uy + (y - ey) * ux; };
    const float mouthDown = down(mx, my);
    const float noseDown = down(nose.x, nose.y);
    // Mouth must lie clearly below eyes, and nose must sit sensibly between eyes and mouth.
    if (mouthDown < eyes * 0.45f || mouthDown > eyes * 2.2f) return false;
    if (noseDown < mouthDown * 0.12f || noseDown > mouthDown * 0.92f) return false;
    return true;
}

bool EnrollGuide::poseReached(const FacePose &pose) const {
    switch (step()) {
    case 1: return pose.yaw - front_.yaw > kTurn;
    case 2: return pose.yaw - front_.yaw < -kTurn;
    case 3: return front_.pitch - pose.pitch > kLift;
    case 4: return pose.pitch - front_.pitch > kDip;
    case 5: return pose.yaw - front_.yaw > kSteepTurn;
    case 6: return pose.yaw - front_.yaw < -kSteepTurn;
    default: return std::fabs(pose.yaw) < kFrontal;
    }
}

EnrollGuide::State EnrollGuide::assess(const IrFrame *frame, const std::optional<DetectedFace> &face, float maxScore,
                                       Clock::time_point now) {
    if (!frame) return State::Dark;
    if (!face || face->score < kMinScore) {
        candidate_.reset();
        return face || maxScore >= kFaint ? State::Faint : State::NoFace;
    }
    const float side = std::max(face->width / float(frame->width), face->height / float(frame->height));
    if (side < kMinSide) return State::TooFar;
    if (side > kMaxSide) return State::TooNear;
    const float cx = (face->x + face->width / 2) / float(frame->width);
    const float cy = (face->y + face->height / 2) / float(frame->height);
    if (std::fabs(cx - 0.5f) > kMaxOffset || std::fabs(cy - 0.5f) > kMaxOffset) return State::OffCenter;
    if (glareOf(*frame, *face) > kMaxGlare) return State::Glare;
    if (step() > 0 && now - stepSince_ < kSettle) return State::Settle;
    if (!poseReached(estimatePose(*face)) && now - stepSince_ < kPosePatience) return State::Turn;
    return State::Ready;
}

EnrollGuide::Offer EnrollGuide::offer(const Embedding &embedding, const DetectedFace &face, Clock::time_point now) {
    if (samples_.empty()) {
        const bool steady = candidate_ && cosineSimilarity(*candidate_, embedding) >= kSteady;
        candidate_ = embedding;
        if (!steady) return Offer::Unsteady;
        front_ = estimatePose(face);
    } else if (cosineSimilarity(samples_.front(), embedding) < (step() >= 5 ? kSamePersonSteep : kSamePerson)) {
        if (++strangers_ < kStrangerFrames) return Offer::OtherFace;
        samples_.clear();
        candidate_.reset();
        strangers_ = 0;
        stepSince_ = now;
        return Offer::StartedOver;
    }
    strangers_ = 0;
    samples_.push_back(embedding);
    stepSince_ = now;
    return Offer::Taken;
}

const char *EnrollGuide::prompt() const {
    return finished() ? "얼굴 데이터를 저장하는 중…" : kPrompts[size_t(step())];
}

const char *EnrollGuide::stateName(State state) {
    switch (state) {
    case State::Dark: return "dark";
    case State::NoFace: return "no_face";
    case State::Faint: return "faint";
    case State::TooFar: return "too_far";
    case State::TooNear: return "too_near";
    case State::OffCenter: return "off_center";
    case State::Glare: return "glare";
    case State::Turn: return "turn";
    case State::Settle: return "settle";
    case State::Ready: return "ready";
    }
    return "";
}

const char *EnrollGuide::message(State state) const {
    switch (state) {
    case State::Dark: return "너무 어두워요 · 카메라가 가려지지 않았는지 확인해 주세요";
    case State::NoFace: return "얼굴을 원 안에 맞춰 주세요";
    case State::Faint: return "얼굴이 잘 보이지 않아요 · 조금 더 가까이 와 주세요";
    case State::TooFar: return "조금 더 가까이 와 주세요";
    case State::TooNear: return "조금만 뒤로 물러나 주세요";
    case State::OffCenter: return "얼굴을 원 가운데로 맞춰 주세요";
    case State::Glare: return "빛이 너무 강해요 · 조금만 뒤로 물러나 주세요";
    default: return prompt();
    }
}

} // namespace lumen_id
