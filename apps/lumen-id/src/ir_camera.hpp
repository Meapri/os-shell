#pragma once

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lumen_id {

struct IrCameraInfo {
    std::string devicePath;
    std::string cardName;
    uint32_t width = 0;
    uint32_t height = 0;
    bool isGreyscale = false;
};

struct IrFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    // Raw 8-bit greyscale pixels (width * height)
    std::vector<uint8_t> raw;
    // Contrast-normalized 8-bit greyscale pixels (width * height)
    std::vector<uint8_t> normalized;
    double mean = 0.0;
    uint8_t p95 = 0;
    uint8_t p99 = 0;
    uint8_t maxVal = 0;
    double saturated = 0.0; // share of blown-out pixels
    // Active IR strobe contrast against recent dark frames (0 if non-strobing IR camera)
    double activeDelta = 0.0;
    double activeP99Delta = 0.0;
    bool strobedCamera = false;
};

// Inspects /dev/video* and finds the best IR camera (GREY format, preferring "IR" in card name).
// If preferredDevice is non-empty and valid, returns it. Virtual cameras are only taken when preferred by name.
std::optional<IrCameraInfo> discoverIrCamera(const std::string &preferredDevice = {});

// "IR" as a word of its own: "HP IR Camera", but not "Virtual Camera".
bool isIrCameraName(std::string_view name);

// Pure image analysis helper (exposed for unit tests).
void analyzeAndNormalizeIrFrame(const uint8_t *raw, uint32_t width, uint32_t height, IrFrame &out);

// Tile-based, clipped histogram equalization (CLAHE). Finds faces in dim frames that the plain tone curve misses, but
// distorts them: good for detection, not for embeddings.
std::vector<uint8_t> equalizeLocalContrast(const uint8_t *grey, uint32_t width, uint32_t height);

// Area-averaged `side` x `side` thumbnail.
std::vector<uint8_t> downsampleGrey(const uint8_t *grey, uint32_t width, uint32_t height, uint32_t side);

// Filters strobed active-IR frames (IR-ON / IR-OFF, or IR-ON / IR-ALT / IR-OFF cadence) from dark frames.
class StrobeFilter {
public:
    // Returns true if `frame` is lit by the IR LED. Updates frame.strobedCamera & frame.activeDelta.
    bool accept(IrFrame &frame);
    void reset();

private:
    int darkCount_ = 0;
    double darkMeanEma_ = 0.0;
    double darkP99Ema_ = 0.0;
};

class IrCamera {
public:
    IrCamera() = default;
    ~IrCamera();
    IrCamera(const IrCamera &) = delete;
    IrCamera &operator=(const IrCamera &) = delete;

    bool open(const std::string &devicePath, std::string *errorOut = nullptr);
    void close();
    bool isOpen() const { return fd_ >= 0; }
    // It was unplugged, or failed: no frame will ever come again
    bool isLost() const { return lost_; }

    const IrCameraInfo &info() const { return info_; }

    // Since open(), for diagnostics
    struct Counters {
        int frames = 0;
        int usable = 0;
        int broken = 0; // short or damaged transfers
    };
    const Counters &counters() const { return counters_; }

    // Captures the next usable active-IR frame, skipping dark strobe frames.
    // Returns std::nullopt on timeout, error, or cancellation.
    std::optional<IrFrame> captureUsableFrame(int timeoutMs, const std::atomic<bool> *cancel = nullptr);
    // Reusable-buffer overload: avoids per-frame heap allocations across capture loops.
    bool captureUsableFrame(int timeoutMs, IrFrame &out, const std::atomic<bool> *cancel = nullptr);

private:
    struct MmapBuffer {
        void *data = nullptr;
        size_t length = 0;
    };

    int fd_ = -1;
    bool streaming_ = false, lost_ = false;
    IrCameraInfo info_;
    std::vector<MmapBuffer> buffers_;
    StrobeFilter strobe_;
    Counters counters_;
};

} // namespace lumen_id
