#include "face_engine.hpp"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string_view>
#include <vector>

namespace lumen_id {
namespace {

constexpr int kSfaceSize = 112;

// Process-shared ONNX Runtime environment with one non-spinning global thread pool shared by YuNet and SFace.
// Disabling busy-spinning (`SetGlobalSpinControl(0)`) eliminates ~100% CPU spin waste between 30fps IR camera frames
// and after scans on laptops while keeping or improving wall-clock latency.
struct SharedOrtEnv {
    int threads = 0;
    Ort::Env env;
    explicit SharedOrtEnv(int intraThreads) : threads(intraThreads), env(makeEnv(intraThreads)) {}

private:
    static Ort::Env makeEnv(int intraThreads) {
        Ort::ThreadingOptions tp;
        tp.SetGlobalIntraOpNumThreads(std::max(1, intraThreads));
        tp.SetGlobalInterOpNumThreads(1);
        tp.SetGlobalSpinControl(0);
        return Ort::Env(tp, ORT_LOGGING_LEVEL_ERROR, "lumen-id");
    }
};

std::shared_ptr<SharedOrtEnv> acquireOrtEnv(int intraThreads) {
    static std::mutex mutex;
    static std::weak_ptr<SharedOrtEnv> weak;
    const std::lock_guard lock(mutex);
    if (auto existing = weak.lock()) return existing;
    auto created = std::make_shared<SharedOrtEnv>(std::max(1, intraThreads));
    weak = created;
    return created;
}

// Standard ArcFace / SFace 5-point destination coordinates for 112x112 face alignment
constexpr std::array<Point2f, 5> kCanonical112 = {{
    {38.2946f, 51.6963f}, // right eye
    {73.5318f, 51.5014f}, // left eye
    {56.0252f, 71.7366f}, // nose tip
    {41.5493f, 92.3655f}, // right mouth corner
    {70.7299f, 92.2041f}, // left mouth corner
}};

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
    const float maxX = float(srcW - 1);
    const float maxY = float(srcH - 1);
    for (int y = 0; y < kSfaceSize; ++y) {
        const float fy = float(y);
        const float baseSx = invMap.m01 * fy + invMap.tx;
        const float baseSy = invMap.m11 * fy + invMap.ty;
        uint8_t *outRow = dst112 + y * kSfaceSize;
        for (int x = 0; x < kSfaceSize; ++x) {
            const float fx = float(x);
            const float sx = invMap.m00 * fx + baseSx;
            const float sy = invMap.m10 * fx + baseSy;
            if (!(sx >= 0.0f && sy >= 0.0f && sx <= maxX && sy <= maxY)) { // also what is no number
                outRow[x] = 0;
                continue;
            }
            const uint32_t x0 = static_cast<uint32_t>(sx);
            const uint32_t y0 = static_cast<uint32_t>(sy);
            const uint32_t x1 = std::min(x0 + 1, srcW - 1);
            const uint32_t y1 = std::min(y0 + 1, srcH - 1);
            const float wx = sx - float(x0);
            const float wy = sy - float(y0);
            const uint8_t *r0 = src + size_t(y0) * srcW;
            const uint8_t *r1 = src + size_t(y1) * srcW;
            const float top = r0[x0] * (1.0f - wx) + r0[x1] * wx;
            const float bot = r1[x0] * (1.0f - wx) + r1[x1] * wx;
            outRow[x] = static_cast<uint8_t>(std::clamp(std::lround(top * (1.0f - wy) + bot * wy), 0L, 255L));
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
    std::shared_ptr<SharedOrtEnv> env;
    std::unique_ptr<Ort::Session> yunet;
    std::unique_ptr<Ort::Session> sface;
    int canvas = 640; // side of YuNet's square input, read from the model
    Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    // Reusable scratch buffers to eliminate per-frame ~5 MB YuNet and 150 KB SFace heap allocations.
    mutable std::mutex runMutex;
    mutable std::vector<float> yunetInput;
    mutable uint32_t lastInnerW = 0, lastInnerH = 0;
    mutable uint32_t lastSrcW = 0, lastDstW = 0;
    mutable std::vector<uint32_t> x0Lut, x1Lut;
    mutable std::vector<float> wxLut;
    mutable std::vector<float> sfaceInput;
};

namespace {

bool validateYunetMetadata(const Ort::Session &session, int &canvasOut, std::string *errorOut) {
    if (session.GetInputCount() < 1 || session.GetOutputCount() < 12) {
        if (errorOut) *errorOut = "YuNet model has unexpected input/output count";
        return false;
    }
    Ort::AllocatorWithDefaultOptions alloc;
    const auto inName = session.GetInputNameAllocated(0, alloc);
    if (!inName || std::string_view(inName.get()) != "input") {
        if (errorOut) *errorOut = "YuNet model missing expected 'input' tensor";
        return false;
    }
    const auto inType = session.GetInputTypeInfo(0);
    const auto inInfo = inType.GetTensorTypeAndShapeInfo();
    if (inInfo.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
        if (errorOut) *errorOut = "YuNet input tensor must be float32";
        return false;
    }
    const auto shape = inInfo.GetShape();
    const int64_t rows = shape.size() == 4 ? shape[2] : -1;
    const int64_t cols = shape.size() == 4 ? shape[3] : -1;
    if (shape.size() != 4 || (shape[1] > 0 && shape[1] != 3) ||
        (rows > 0 && (rows != cols || rows % 32 != 0 || rows > 4096))) {
        if (errorOut) *errorOut = "YuNet model has an unsupported input size";
        return false;
    }

    static constexpr std::array<std::string_view, 12> kExpectedOuts = {
        "cls_8", "cls_16", "cls_32", "obj_8", "obj_16", "obj_32",
        "bbox_8", "bbox_16", "bbox_32", "kps_8", "kps_16", "kps_32",
    };
    const size_t outCount = session.GetOutputCount();
    std::vector<std::string> outNames;
    outNames.reserve(outCount);
    for (size_t i = 0; i < outCount; ++i) {
        const auto outType = session.GetOutputTypeInfo(i);
        if (outType.GetTensorTypeAndShapeInfo().GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            continue;
        }
        if (auto name = session.GetOutputNameAllocated(i, alloc)) outNames.emplace_back(name.get());
    }
    for (const auto expected : kExpectedOuts) {
        if (std::ranges::find(outNames, expected) == outNames.end()) {
            if (errorOut) *errorOut = "YuNet model missing output tensor: " + std::string(expected);
            return false;
        }
    }
    canvasOut = rows > 0 ? int(rows) : 640;
    return true;
}

bool validateSfaceMetadata(const Ort::Session &session, std::string *errorOut) {
    if (session.GetInputCount() < 1 || session.GetOutputCount() < 1) {
        if (errorOut) *errorOut = "SFace model has unexpected input/output count";
        return false;
    }
    Ort::AllocatorWithDefaultOptions alloc;
    const auto inName = session.GetInputNameAllocated(0, alloc);
    if (!inName || std::string_view(inName.get()) != "data") {
        if (errorOut) *errorOut = "SFace model missing expected 'data' tensor";
        return false;
    }
    const auto inType = session.GetInputTypeInfo(0);
    const auto inInfo = inType.GetTensorTypeAndShapeInfo();
    const auto shape = inInfo.GetShape();
    if (inInfo.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || shape.size() != 4 ||
        (shape[2] > 0 && shape[2] != kSfaceSize) || (shape[3] > 0 && shape[3] != kSfaceSize)) {
        if (errorOut) *errorOut = "SFace model has an unsupported input shape";
        return false;
    }
    bool hasFc1 = false;
    for (size_t i = 0; i < session.GetOutputCount(); ++i) {
        auto name = session.GetOutputNameAllocated(i, alloc);
        if (name && std::string_view(name.get()) == "fc1") {
            const auto outType = session.GetOutputTypeInfo(i);
            const auto outInfo = outType.GetTensorTypeAndShapeInfo();
            if (outInfo.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) hasFc1 = true;
            break;
        }
    }
    if (!hasFc1) {
        if (errorOut) *errorOut = "SFace model missing float32 'fc1' output";
        return false;
    }
    return true;
}

} // namespace

FaceEngine::FaceEngine() : impl_(std::make_unique<Impl>()) {}
FaceEngine::~FaceEngine() = default;

bool FaceEngine::load(const Config &config, std::string *errorOut) {
    impl_->config = config;
    impl_->yunet.reset();
    impl_->sface.reset();
    impl_->yunetInput.clear();
    impl_->yunetInput.shrink_to_fit();
    impl_->sfaceInput.clear();
    impl_->sfaceInput.shrink_to_fit();
    impl_->lastInnerW = impl_->lastInnerH = impl_->lastSrcW = impl_->lastDstW = 0;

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
        const int wantedThreads = std::max(1, config.intraOpThreads);
        impl_->env = acquireOrtEnv(wantedThreads);
        Ort::SessionOptions opts;
        if (impl_->env->threads == wantedThreads) {
            opts.DisablePerSessionThreads(); // share one global non-spinning pool across YuNet + SFace
        } else {
            opts.SetIntraOpNumThreads(wantedThreads);
            opts.SetInterOpNumThreads(1);
        }
        opts.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        opts.AddConfigEntry("session.intra_op.allow_spinning", "0");
        opts.AddConfigEntry("session.inter_op.allow_spinning", "0");
        opts.DisableCpuMemArena(); // prevents ~28 MB arena retention while keeping inference latency equal/faster

        impl_->yunet = std::make_unique<Ort::Session>(impl_->env->env, config.yunetModelPath.c_str(), opts);
        impl_->sface = std::make_unique<Ort::Session>(impl_->env->env, config.sfaceModelPath.c_str(), opts);

        if (!validateYunetMetadata(*impl_->yunet, impl_->canvas, errorOut) ||
            !validateSfaceMetadata(*impl_->sface, errorOut)) {
            impl_->yunet.reset();
            impl_->sface.reset();
            return false;
        }
    } catch (const std::exception &e) { // Ort::Exception is one
        if (errorOut) *errorOut = e.what();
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

    const std::lock_guard runLock(impl_->runMutex);

    // The picture goes into the top left corner of the canvas and the rest stays black. YuNet finds faces of up to
    // about 300 px best, so a small picture is not blown up to fill the canvas: a near face would outgrow that.
    const int canvas = impl_->canvas;
    const double fit = double(std::clamp(impl_->config.detectSide, 32, canvas)) / double(std::max(width, height));
    const uint32_t innerW = std::clamp(uint32_t(std::lround(width * fit)), 1u, uint32_t(canvas));
    const uint32_t innerH = std::clamp(uint32_t(std::lround(height * fit)), 1u, uint32_t(canvas));

    // YuNet input: [1, 3, canvas, canvas] float32 in [0, 255]. Reuse buffer across frames and only zero margins if shrunk.
    const size_t plane = size_t(canvas) * size_t(canvas);
    auto &input = impl_->yunetInput;
    if (input.size() != 3 * plane) {
        input.assign(3 * plane, 0.0f);
        impl_->lastInnerW = 0;
        impl_->lastInnerH = 0;
    } else {
        const size_t cStride = size_t(canvas);
        if (innerW < impl_->lastInnerW) {
            const uint32_t clearH = std::max(innerH, impl_->lastInnerH);
            const size_t clearCols = size_t(impl_->lastInnerW - innerW);
            for (size_t p = 0; p < 3; ++p) {
                float *base = input.data() + p * plane;
                for (uint32_t y = 0; y < clearH; ++y) {
                    std::memset(base + size_t(y) * cStride + innerW, 0, clearCols * sizeof(float));
                }
            }
        }
        if (innerH < impl_->lastInnerH) {
            const size_t clearCols = size_t(std::max(innerW, impl_->lastInnerW));
            for (size_t p = 0; p < 3; ++p) {
                float *base = input.data() + p * plane;
                for (uint32_t y = innerH; y < impl_->lastInnerH; ++y) {
                    std::memset(base + size_t(y) * cStride, 0, clearCols * sizeof(float));
                }
            }
        }
    }
    impl_->lastInnerW = innerW;
    impl_->lastInnerH = innerH;

    // Cache horizontal bilinear indices/weights for the current (width, innerW) pair.
    if (impl_->lastSrcW != width || impl_->lastDstW != innerW) {
        impl_->lastSrcW = width;
        impl_->lastDstW = innerW;
        impl_->x0Lut.resize(innerW);
        impl_->x1Lut.resize(innerW);
        impl_->wxLut.resize(innerW);
        const float scaleX = float(width) / float(innerW);
        const float maxSrcX = float(width - 1);
        for (uint32_t x = 0; x < innerW; ++x) {
            const float sx = std::clamp((float(x) + 0.5f) * scaleX - 0.5f, 0.0f, maxSrcX);
            const uint32_t x0 = static_cast<uint32_t>(sx);
            impl_->x0Lut[x] = x0;
            impl_->x1Lut[x] = std::min(x0 + 1, width - 1);
            impl_->wxLut[x] = sx - float(x0);
        }
    }

    // Fused bilinear resize straight into all 3 CHW planes of the top-left innerW x innerH region (exact uint8 rounding).
    const float scaleY = float(height) / float(innerH);
    const float maxSrcY = float(height - 1);
    const uint32_t *x0Lut = impl_->x0Lut.data();
    const uint32_t *x1Lut = impl_->x1Lut.data();
    const float *wxLut = impl_->wxLut.data();
    float *plane0 = input.data();
    float *plane1 = plane0 + plane;
    float *plane2 = plane1 + plane;
    for (uint32_t y = 0; y < innerH; ++y) {
        const float sy = std::clamp((float(y) + 0.5f) * scaleY - 0.5f, 0.0f, maxSrcY);
        const uint32_t y0 = static_cast<uint32_t>(sy);
        const uint32_t y1 = std::min(y0 + 1, height - 1);
        const float wy = sy - float(y0);
        const float invWy = 1.0f - wy;
        const uint8_t *row0 = grey + size_t(y0) * width;
        const uint8_t *row1 = grey + size_t(y1) * width;
        const size_t rowOff = size_t(y) * size_t(canvas);
        float *p0 = plane0 + rowOff;
        float *p1 = plane1 + rowOff;
        float *p2 = plane2 + rowOff;
        for (uint32_t x = 0; x < innerW; ++x) {
            const uint32_t x0 = x0Lut[x], x1 = x1Lut[x];
            const float wx = wxLut[x];
            const float invWx = 1.0f - wx;
            const float top = row0[x0] * invWx + row0[x1] * wx;
            const float bot = row1[x0] * invWx + row1[x1] * wx;
            const float val = float(static_cast<uint8_t>(std::clamp(std::lround(top * invWy + bot * wy), 0L, 255L)));
            p0[x] = val;
            p1[x] = val;
            p2[x] = val;
        }
    }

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
    const float scaleYOut = float(height) / float(innerH);
    const float thresh = impl_->config.detectThreshold;
    const float threshSq = thresh * thresh;
    float maxProd = 0.0f;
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
                const float prod = cScore * oScore;
                if (prod > maxProd) maxProd = prod;
                if (!(prod >= threshSq)) continue; // nor what is no number: it cannot be sorted
                const float score = std::sqrt(prod);
                if (!(score >= thresh)) continue;

                const float cx = (float(c) + bbox[idx * 4 + 0]) * float(stride);
                const float cy = (float(r) + bbox[idx * 4 + 1]) * float(stride);
                const float bw = std::exp(bbox[idx * 4 + 2]) * float(stride);
                const float bh = std::exp(bbox[idx * 4 + 3]) * float(stride);

                DetectedFace face;
                face.x = (cx - bw * 0.5f) * scaleX;
                face.y = (cy - bh * 0.5f) * scaleYOut;
                face.width = bw * scaleX;
                face.height = bh * scaleYOut;
                face.score = score;
                if (face.width < impl_->config.minFacePixels || face.height < impl_->config.minFacePixels) continue;

                for (size_t k = 0; k < 5; ++k) {
                    face.landmarks[k].x = (float(c) + kps[idx * 10 + 2 * k + 0]) * float(stride) * scaleX;
                    face.landmarks[k].y = (float(r) + kps[idx * 10 + 2 * k + 1]) * float(stride) * scaleYOut;
                }
                if (isPlausible(face, width, height)) candidates.push_back(face);
            }
        }
    }
    if (stats) stats->maxScore = std::sqrt(maxProd);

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

    const std::lock_guard runLock(impl_->runMutex);

    // SFace input: [1, 3, 112, 112] float32 in [0, 255]. Reuse persistent buffer across calls.
    constexpr size_t plane = size_t(kSfaceSize) * kSfaceSize;
    auto &input = impl_->sfaceInput;
    if (input.size() != 3 * plane) input.resize(3 * plane);
    float *p0 = input.data();
    float *p1 = p0 + plane;
    float *p2 = p1 + plane;
    for (size_t i = 0; i < plane; ++i) {
        const float v = float(crop[i]);
        p0[i] = v;
        p1[i] = v;
        p2[i] = v;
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

void FaceEngine::trimScratch() const {
    if (!impl_) return;
    const std::lock_guard runLock(impl_->runMutex);
    std::vector<float>().swap(impl_->yunetInput);
    std::vector<float>().swap(impl_->sfaceInput);
    std::vector<uint32_t>().swap(impl_->x0Lut);
    std::vector<uint32_t>().swap(impl_->x1Lut);
    std::vector<float>().swap(impl_->wxLut);
    impl_->lastInnerW = impl_->lastInnerH = impl_->lastSrcW = impl_->lastDstW = 0;
}

} // namespace lumen_id
