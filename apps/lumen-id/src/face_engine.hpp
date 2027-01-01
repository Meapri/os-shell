#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lumen_id {

struct Point2f {
    float x = 0.0f;
    float y = 0.0f;
};

struct DetectedFace {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float score = 0.0f;
    // 5 YuNet/ArcFace landmarks: right_eye, left_eye, nose, right_mouth, left_mouth
    std::array<Point2f, 5> landmarks{};
};

using Embedding = std::array<float, 128>;

struct Similarity2D {
    // Maps destination (112x112) pixel -> source pixel:
    //   sx = m00 * dx + m01 * dy + tx
    //   sy = m10 * dx + m11 * dy + ty
    float m00 = 1.0f, m01 = 0.0f, tx = 0.0f;
    float m10 = 0.0f, m11 = 1.0f, ty = 0.0f;
    bool valid = false;
};

// Computes inverse 2D similarity transform mapping canonical 112x112 ArcFace/SFace coordinates to source image coordinates.
Similarity2D estimateInverseFaceAlignment(const std::array<Point2f, 5> &srcLandmarks);

// Warps an 8-bit greyscale image into an aligned 112x112 8-bit crop using bilinear interpolation.
void warpAlignedFace112(const uint8_t *src, uint32_t srcW, uint32_t srcH, const Similarity2D &invMap, uint8_t *dst112);

// Computes L2-normalized cosine similarity between two embeddings (returns in [-1, 1]).
float cosineSimilarity(const Embedding &a, const Embedding &b);
void l2Normalize(Embedding &emb);

class FaceEngine {
public:
    struct Config {
        std::string yunetModelPath = "/usr/share/lumen-id/models/face_detection_yunet_2023mar.onnx";
        std::string sfaceModelPath = "/usr/share/lumen-id/models/face_recognition_sface_2021dec.onnx";
        int intraOpThreads = 3;
        float detectThreshold = 0.55f; // empty scenes stay below 0.35, faces score 0.8 and more
        float minFacePixels = 40.0f;
        int detectSide = 360; // the frame's longer side is scaled to this before YuNet sees it
    };

    FaceEngine();
    ~FaceEngine();
    FaceEngine(const FaceEngine &) = delete;
    FaceEngine &operator=(const FaceEngine &) = delete;

    bool load(const Config &config, std::string *errorOut = nullptr);
    bool isLoaded() const;

    // Detects the best (largest/highest-score) face in a normalized 8-bit greyscale frame.
    // `stats` tells apart "nobody there", "somebody, but below the threshold" and "the model could not run".
    struct DetectStats {
        float maxScore = 0.0f; // over the whole frame, before any threshold
        std::string error;
    };
    std::optional<DetectedFace> detectFace(const uint8_t *grey, uint32_t width, uint32_t height,
                                           DetectStats *stats = nullptr) const;

    // Extracts an L2-normalized 128-d SFace embedding from a detected face in `grey`.
    std::optional<Embedding> extractEmbedding(const uint8_t *grey, uint32_t width, uint32_t height,
                                              const DetectedFace &face) const;

    // Releases reusable inference scratch buffers (~5 MB) between scans so idle daemon RSS stays minimal.
    void trimScratch() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace lumen_id
