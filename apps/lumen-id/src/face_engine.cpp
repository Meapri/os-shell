#include "face_engine.hpp"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <vector>

namespace lumen_id {
namespace {

constexpr int kSfaceSize = 112;

// Standard ArcFace / SFace 5-point destination coordinates for 112x112 face alignment
constexpr std::array<Point2f, 5> kCanonical112 = {{
    {38.2946f, 51.6963f}, // right eye
    {73.5318f, 51.5014f}, // left eye
    {56.0252f, 71.7366f}, // nose tip
    {41.5493f, 92.3655f}, // right mouth corner
    {70.7299f, 92.2041f}, // left mouth corner
}};

void resizeGreyBilinear(const uint8_t *src, uint32_t srcW, uint32_t srcH, uint8_t *dst, uint32_t dstW, uint32_t dstH) {
    const float scaleX = float(srcW) / float(dstW);
    const float scaleY = float(srcH) / float(dstH);
    for (uint32_t y = 0; y < dstH; ++y) {
        const float sy = std::clamp((float(y) + 0.5f) * scaleY - 0.5f, 0.0f, float(srcH - 1));
        const uint32_t y0 = static_cast<uint32_t>(sy);
        const uint32_t y1 = std::min(y0 + 1, srcH - 1);
        const float wy = sy - float(y0);
        const uint8_t *row0 = src + size_t(y0) * srcW;
        const uint8_t *row1 = src + size_t(y1) * srcW;
        uint8_t *outRow = dst + size_t(y) * dstW;
        for (uint32_t x = 0; x < dstW; ++x) {
            const float sx = std::clamp((float(x) + 0.5f) * scaleX - 0.5f, 0.0f, float(srcW - 1));
            const uint32_t x0 = static_cast<uint32_t>(sx);
            const uint32_t x1 = std::min(x0 + 1, srcW - 1);
            const float wx = sx - float(x0);
            const float top = row0[x0] * (1.0f - wx) + row0[x1] * wx;
            const float bot = row1[x0] * (1.0f - wx) + row1[x1] * wx;
            outRow[x] = static_cast<uint8_t>(std::clamp(std::lround(top * (1.0f - wy) + bot * wy), 0L, 255L));
        }
    }
}

// A model's output is not to be trusted with an index or a cast. A face several times the size of the picture is none.
bool isPlausible(const DetectedFace &face, uint32_t width, uint32_t height) {
    const float limit = 4.0f * float(std::max(width, height));
    const auto fine = [limit](float value) { return std::isfinite(value) && std::fabs(value) <= limit; };
    return fine(face.x) && fine(face.y) && fine(face.width) && fine(face.height) &&
           std::ranges::all_of(face.landmarks, [&](const Point2f &p) { return fine(p.x) && fine(p.y); });
}

// The data of an output with exactly so many floats, or null
const float *floatsOf(const Ort::Value &output, size_t count) {
    if (!output.IsTensor()) return nullptr;
    const auto info = output.GetTensorTypeAndShapeInfo();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || info.GetElementCount() != count) return nullptr;
    return output.GetTensorData<float>();
}

float iou(const DetectedFace &a, const DetectedFace &b) {
    const float x1 = std::max(a.x, b.x);
    const float y1 = std::max(a.y, b.y);
    const float x2 = std::min(a.x + a.width, b.x + b.width);
    const float y2 = std::min(a.y + a.height, b.y + b.height);
    const float inter = std::max(0.0f, x2 - x1) * std::max(0.0f, y2 - y1);
    const float areaA = std::max(0.0f, a.width) * std::max(0.0f, a.height);
    const float areaB = std::max(0.0f, b.width) * std::max(0.0f, b.height);
    const float uni = areaA + areaB - inter;
    return uni > 1e-6f ? inter / uni : 0.0f;
}

} // namespace

Similarity2D estimateInverseFaceAlignment(const std::array<Point2f, 5> &srcLandmarks) {
    // Closed-form 2D similarity (rotation + uniform scale + translation) mapping kCanonical112 -> srcLandmarks:
    //   [sx]   [ a  -b ] [dx]   [tx]
    //   [sy] = [ b   a ] [dy] + [ty]
    double dstMx = 0, dstMy = 0, srcMx = 0, srcMy = 0;
    for (int i = 0; i < 5; ++i) {
        dstMx += kCanonical112[size_t(i)].x;
        dstMy += kCanonical112[size_t(i)].y;
        srcMx += srcLandmarks[size_t(i)].x;
        srcMy += srcLandmarks[size_t(i)].y;
    }
    dstMx /= 5.0;
    dstMy /= 5.0;
    srcMx /= 5.0;
    srcMy /= 5.0;

    double denom = 0.0;
    double numA = 0.0;
    double numB = 0.0;
    for (int i = 0; i < 5; ++i) {
        const double dx = kCanonical112[size_t(i)].x - dstMx;
        const double dy = kCanonical112[size_t(i)].y - dstMy;
        const double sx = srcLandmarks[size_t(i)].x - srcMx;
        const double sy = srcLandmarks[size_t(i)].y - srcMy;
        denom += dx * dx + dy * dy;
        numA += dx * sx + dy * sy;
        numB += dx * sy - dy * sx;
    }
    if (denom < 1e-6) return {};

    const double a = numA / denom;
    const double b = numB / denom;
    const double tx = srcMx - (a * dstMx - b * dstMy);
    const double ty = srcMy - (b * dstMx + a * dstMy);

    Similarity2D out;
    out.m00 = float(a);
    out.m01 = float(-b);
    out.tx = float(tx);
    out.m10 = float(b);
    out.m11 = float(a);
    out.ty = float(ty);
    out.valid = (a * a + b * b) > 1e-4 && std::isfinite(a * a + b * b) && std::isfinite(tx) && std::isfinite(ty);
    return out;
}

void warpAlignedFace112(const uint8_t *src, uint32_t srcW, uint32_t srcH, const Similarity2D &invMap, uint8_t *dst112) {
    for (int y = 0; y < kSfaceSize; ++y) {
        for (int x = 0; x < kSfaceSize; ++x) {
            const float sx = invMap.m00 * float(x) + invMap.m01 * float(y) + invMap.tx;
            const float sy = invMap.m10 * float(x) + invMap.m11 * float(y) + invMap.ty;
            if (!(sx >= 0.0f && sy >= 0.0f && sx <= float(srcW - 1) && sy <= float(srcH - 1))) { // also what is no number
                dst112[y * kSfaceSize + x] = 0;
                continue;
            }
            const uint32_t x0 = static_cast<uint32_t>(sx);
            const uint32_t y0 = static_cast<uint32_t>(sy);
            const uint32_t x1 = std::min(x0 + 1, srcW - 1);
            const uint32_t y1 = std::min(y0 + 1, srcH - 1);
            const float wx = sx - float(x0);
            const float wy = sy - float(y0);
            const float top = src[size_t(y0) * srcW + x0] * (1.0f - wx) + src[size_t(y0) * srcW + x1] * wx;
            const float bot = src[size_t(y1) * srcW + x0] * (1.0f - wx) + src[size_t(y1) * srcW + x1] * wx;
            dst112[y * kSfaceSize + x] = static_cast<uint8_t>(std::clamp(std::lround(top * (1.0f - wy) + bot * wy), 0L, 255L));
        }
    }
}

void l2Normalize(Embedding &emb) {
    double sumSq = 0.0;
    for (float v : emb) sumSq += double(v) * double(v);
    const double norm = std::sqrt(sumSq);
    if (norm > 1e-12) {
        const float inv = float(1.0 / norm);
        for (float &v : emb) v *= inv;
    }
}

float cosineSimilarity(const Embedding &a, const Embedding &b) {
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += double(a[i]) * double(b[i]);
        na += double(a[i]) * double(a[i]);
        nb += double(b[i]) * double(b[i]);
    }
    const double denom = std::sqrt(na * nb);
    return denom > 1e-12 ? float(dot / denom) : 0.0f;
}

struct FaceEngine::Impl {
    Config config;
    std::unique_ptr<Ort::Env> env;
    std::unique_ptr<Ort::Session> yunet;
    std::unique_ptr<Ort::Session> sface;
    int canvas = 640; // side of YuNet's square input, read from the model
    Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
};

FaceEngine::FaceEngine() : impl_(std::make_unique<Impl>()) {}
FaceEngine::~FaceEngine() = default;

bool FaceEngine::load(const Config &config, std::string *errorOut) {
    impl_->config = config;
    impl_->yunet.reset();
    impl_->sface.reset();

    std::error_code ec;
    if (!std::filesystem::is_regular_file(config.yunetModelPath, ec)) {
        if (errorOut) *errorOut = "YuNet model not found: " + config.yunetModelPath;
        return false;
    }
    if (!std::filesystem::is_regular_file(config.sfaceModelPath, ec)) {
        if (errorOut) *errorOut = "SFace model not found: " + config.sfaceModelPath;
        return false;
    }

    try {
        impl_->env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_ERROR, "lumen-id");
        Ort::SessionOptions opts;
        opts.SetIntraOpNumThreads(std::max(1, config.intraOpThreads));
        opts.SetInterOpNumThreads(1);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

        impl_->yunet = std::make_unique<Ort::Session>(*impl_->env, config.yunetModelPath.c_str(), opts);
        impl_->sface = std::make_unique<Ort::Session>(*impl_->env, config.sfaceModelPath.c_str(), opts);

        // The published YuNet export accepts exactly one size (640x640) and throws for any other. Models with
        // dynamic axes report -1 and take whatever multiple of 32 they are given.
        const auto shape = impl_->yunet->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
        const int64_t rows = shape.size() == 4 ? shape[2] : -1;
        const int64_t cols = shape.size() == 4 ? shape[3] : -1;
        if (rows > 0 && (rows != cols || rows % 32 != 0 || rows > 4096)) {
            if (errorOut) *errorOut = "YuNet model has an unsupported input size";
            impl_->yunet.reset();
            impl_->sface.reset();
            return false;
        }
        impl_->canvas = rows > 0 ? int(rows) : 640;
    } catch (const std::exception &e) { // Ort::Exception is one
        if (errorOut) *errorOut = e.what();
        impl_->yunet.reset();
        impl_->sface.reset();
        return false;
    }

    // A model that loads but cannot run must fail here, not look like "no face" on every frame.
    const std::vector<uint8_t> blank(64 * 64, 0);
    DetectStats stats;
    detectFace(blank.data(), 64, 64, &stats);
    if (!stats.error.empty()) {
        if (errorOut) *errorOut = "YuNet inference failed: " + stats.error;
        impl_->yunet.reset();
        impl_->sface.reset();
        return false;
    }
    return true;
}

bool FaceEngine::isLoaded() const {
    return impl_ && impl_->yunet && impl_->sface;
}

std::optional<DetectedFace> FaceEngine::detectFace(const uint8_t *grey, uint32_t width, uint32_t height,
                                                   DetectStats *stats) const {
    if (stats) *stats = {};
    if (!isLoaded() || !grey || width < 32 || height < 32) return std::nullopt;

    // The picture goes into the top left corner of the canvas and the rest stays black. YuNet finds faces of up to
    // about 300 px best, so a small picture is not blown up to fill the canvas: a near face would outgrow that.
    const int canvas = impl_->canvas;
    const double fit = double(std::clamp(impl_->config.detectSide, 32, canvas)) / double(std::max(width, height));
    const uint32_t innerW = std::clamp(uint32_t(std::lround(width * fit)), 1u, uint32_t(canvas));
    const uint32_t innerH = std::clamp(uint32_t(std::lround(height * fit)), 1u, uint32_t(canvas));
    std::vector<uint8_t> resized(size_t(innerW) * innerH);
    resizeGreyBilinear(grey, width, height, resized.data(), innerW, innerH);

    // YuNet input: [1, 3, canvas, canvas] float32 in [0, 255]
    const size_t plane = size_t(canvas) * size_t(canvas);
    std::vector<float> input(3 * plane, 0.0f);
    for (uint32_t y = 0; y < innerH; ++y) {
        for (uint32_t x = 0; x < innerW; ++x) input[size_t(y) * canvas + x] = float(resized[size_t(y) * innerW + x]);
    }
    std::copy_n(input.begin(), plane, input.begin() + ptrdiff_t(plane));
    std::copy_n(input.begin(), plane, input.begin() + ptrdiff_t(2 * plane));

    const std::array<int64_t, 4> inShape = {1, 3, canvas, canvas};
    static constexpr const char *kInNames[] = {"input"};
    static constexpr const char *kOutNames[] = {
        "cls_8", "cls_16", "cls_32",
        "obj_8", "obj_16", "obj_32",
        "bbox_8", "bbox_16", "bbox_32",
        "kps_8", "kps_16", "kps_32",
    };

    std::vector<Ort::Value> outputs;
    std::array<const float *, 12> data{};
    try {
        const Ort::Value inTensor = Ort::Value::CreateTensor<float>(
            impl_->memInfo, input.data(), input.size(), inShape.data(), inShape.size()
        );
        outputs = impl_->yunet->Run(Ort::RunOptions{nullptr}, kInNames, &inTensor, 1, kOutNames, 12);
        constexpr std::array<size_t, 4> kValues = {1, 1, 4, 10}; // of cls, obj, bbox and kps, for each cell
        bool complete = outputs.size() == data.size();
        for (size_t i = 0; complete && i < data.size(); ++i) {
            const size_t side = size_t(canvas) >> (3 + i % 3);
            data[i] = floatsOf(outputs[i], side * side * kValues[i / 3]);
            complete = data[i] != nullptr;
        }
        if (!complete) {
            if (stats) stats->error = "unexpected YuNet output shape";
            return std::nullopt;
        }
    } catch (const std::exception &e) {
        if (stats) stats->error = e.what();
        return std::nullopt;
    }

    const float scaleX = float(width) / float(innerW);
    const float scaleY = float(height) / float(innerH);
    constexpr std::array<int, 3> kStrides = {8, 16, 32};

    std::vector<DetectedFace> candidates;
    for (size_t s = 0; s < 3; ++s) {
        const int stride = kStrides[s];
        const int cols = canvas / stride;
        const int rows = canvas / stride;
        const float *cls = data[s], *obj = data[3 + s], *bbox = data[6 + s], *kps = data[9 + s];

        for (int r = 0; r < rows; ++r) {
            for (int c = 0; c < cols; ++c) {
                const size_t idx = size_t(r * cols + c);
                const float cScore = std::clamp(cls[idx], 0.0f, 1.0f);
                const float oScore = std::clamp(obj[idx], 0.0f, 1.0f);
                const float score = std::sqrt(cScore * oScore);
                if (stats) stats->maxScore = std::max(stats->maxScore, score);
                if (!(score >= impl_->config.detectThreshold)) continue; // nor what is no number: it cannot be sorted

                const float cx = (float(c) + bbox[idx * 4 + 0]) * float(stride);
                const float cy = (float(r) + bbox[idx * 4 + 1]) * float(stride);
                const float bw = std::exp(bbox[idx * 4 + 2]) * float(stride);
                const float bh = std::exp(bbox[idx * 4 + 3]) * float(stride);

                DetectedFace face;
                face.x = (cx - bw * 0.5f) * scaleX;
                face.y = (cy - bh * 0.5f) * scaleY;
                face.width = bw * scaleX;
                face.height = bh * scaleY;
                face.score = score;
                if (face.width < impl_->config.minFacePixels || face.height < impl_->config.minFacePixels) continue;

                for (size_t k = 0; k < 5; ++k) {
                    face.landmarks[k].x = (float(c) + kps[idx * 10 + 2 * k + 0]) * float(stride) * scaleX;
                    face.landmarks[k].y = (float(r) + kps[idx * 10 + 2 * k + 1]) * float(stride) * scaleY;
                }
                if (isPlausible(face, width, height)) candidates.push_back(face);
            }
        }
    }

    if (candidates.empty()) return std::nullopt;

    // Sort by score descending, run NMS, then pick the most prominent (largest score * area) face.
    std::sort(candidates.begin(), candidates.end(), [](const DetectedFace &a, const DetectedFace &b) {
        return a.score > b.score;
    });

    std::vector<DetectedFace> kept;
    for (const auto &cand : candidates) {
        bool suppressed = false;
        for (const auto &k : kept) {
            if (iou(cand, k) > 0.35f) {
                suppressed = true;
                break;
            }
        }
        if (!suppressed) kept.push_back(cand);
    }

    auto best = std::max_element(kept.begin(), kept.end(), [](const DetectedFace &a, const DetectedFace &b) {
        return (a.width * a.height * a.score) < (b.width * b.height * b.score);
    });
    return *best;
}

std::optional<Embedding> FaceEngine::extractEmbedding(const uint8_t *grey, uint32_t width, uint32_t height,
                                                      const DetectedFace &face) const {
    if (!isLoaded() || !grey || width < 32 || height < 32) return std::nullopt;

    const Similarity2D invMap = estimateInverseFaceAlignment(face.landmarks);
    if (!invMap.valid) return std::nullopt;

    std::array<uint8_t, kSfaceSize * kSfaceSize> crop{};
    warpAlignedFace112(grey, width, height, invMap, crop.data());

    // SFace input: [1, 3, 112, 112] float32 in [0, 255]
    constexpr size_t plane = size_t(kSfaceSize) * kSfaceSize;
    std::vector<float> input(3 * plane);
    for (size_t i = 0; i < plane; ++i) {
        const float v = float(crop[i]);
        input[i] = v;
        input[plane + i] = v;
        input[2 * plane + i] = v;
    }

    const std::array<int64_t, 4> inShape = {1, 3, kSfaceSize, kSfaceSize};
    static constexpr const char *kInNames[] = {"data"};
    static constexpr const char *kOutNames[] = {"fc1"};

    Embedding emb{};
    try {
        const Ort::Value inTensor = Ort::Value::CreateTensor<float>(
            impl_->memInfo, input.data(), input.size(), inShape.data(), inShape.size()
        );
        const auto outputs = impl_->sface->Run(Ort::RunOptions{nullptr}, kInNames, &inTensor, 1, kOutNames, 1);
        const float *data = outputs.size() == 1 ? floatsOf(outputs[0], emb.size()) : nullptr;
        if (!data || !std::all_of(data, data + emb.size(), [](float v) { return std::isfinite(v); })) return std::nullopt;
        std::copy_n(data, emb.size(), emb.begin());
    } catch (const std::exception &) {
        return std::nullopt;
    }
    l2Normalize(emb);
    return emb;
}

} // namespace lumen_id
