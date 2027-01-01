#include "ir_camera.hpp"

#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>

namespace lumen_id {
namespace {

int xioctl(int fd, unsigned long request, void *arg) {
    int r;
    do {
        r = ioctl(fd, request, arg);
    } while (r == -1 && errno == EINTR);
    return r;
}

std::optional<IrCameraInfo> probeDevice(const std::string &path, bool mayBeVirtual) {
    int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return std::nullopt;

    v4l2_capability cap{};
    if (xioctl(fd, VIDIOC_QUERYCAP, &cap) < 0) {
        ::close(fd);
        return std::nullopt;
    }

    const uint32_t devCaps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
    // Whoever may write to a loopback device could show it any face
    const std::string_view driver(reinterpret_cast<const char *>(cap.driver), strnlen(reinterpret_cast<const char *>(cap.driver), sizeof(cap.driver)));
    const bool isVirtual = driver.find("loopback") != driver.npos || driver == "vivid";
    if (!(devCaps & V4L2_CAP_VIDEO_CAPTURE) || (isVirtual && !mayBeVirtual)) {
        ::close(fd);
        return std::nullopt;
    }

    bool hasGrey = false;
    v4l2_fmtdesc fmtdesc{};
    fmtdesc.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    for (fmtdesc.index = 0; xioctl(fd, VIDIOC_ENUM_FMT, &fmtdesc) == 0; ++fmtdesc.index) {
        if (fmtdesc.pixelformat == V4L2_PIX_FMT_GREY || fmtdesc.pixelformat == V4L2_PIX_FMT_Y16) {
            hasGrey = true;
            break;
        }
    }

    v4l2_format fmt{};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    uint32_t width = 0, height = 0;
    if (xioctl(fd, VIDIOC_G_FMT, &fmt) == 0) {
        width = fmt.fmt.pix.width;
        height = fmt.fmt.pix.height;
        if (fmt.fmt.pix.pixelformat == V4L2_PIX_FMT_GREY) hasGrey = true;
    }

    ::close(fd);
    if (!hasGrey) return std::nullopt;

    IrCameraInfo info;
    info.devicePath = path;
    info.cardName.assign(reinterpret_cast<const char *>(cap.card), strnlen(reinterpret_cast<const char *>(cap.card), sizeof(cap.card)));
    info.width = width;
    info.height = height;
    info.isGreyscale = true;
    return info;
}

constexpr float kToneCurve = 12.0f;

} // namespace

bool isIrCameraName(std::string_view name) {
    const auto letter = [&](size_t at) { return at < name.size() && std::isalpha(static_cast<unsigned char>(name[at])); };
    for (size_t at = 0; at + 2 <= name.size(); ++at) {
        if ((name[at] | 32) == 'i' && (name[at + 1] | 32) == 'r' && !(at > 0 && letter(at - 1)) && !letter(at + 2)) return true;
    }
    return false;
}

std::optional<IrCameraInfo> discoverIrCamera(const std::string &preferredDevice) {
    if (!preferredDevice.empty()) {
        if (auto info = probeDevice(preferredDevice, true)) return info;
    }

    std::vector<std::string> candidates;
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator("/dev", ec)) {
        const auto name = entry.path().filename().string();
        if (name.rfind("video", 0) == 0) {
            candidates.push_back(entry.path().string());
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const std::string &a, const std::string &b) {
        if (a.size() != b.size()) return a.size() < b.size();
        return a < b;
    });

    std::optional<IrCameraInfo> fallback;
    for (const auto &path : candidates) {
        auto info = probeDevice(path, false);
        if (!info) continue;
        if (isIrCameraName(info->cardName)) return info;
        if (!fallback) fallback = std::move(info);
    }
    return fallback;
}

namespace {

// Computes frame brightness statistics directly on the raw buffer without allocating or tone-mapping.
uint8_t analyzeIrStats(const uint8_t *raw, uint32_t width, uint32_t height, IrFrame &out) {
    const size_t n = size_t(width) * size_t(height);
    out.width = width;
    out.height = height;
    out.activeDelta = 0.0;
    out.activeP99Delta = 0.0;
    out.strobedCamera = false;
    if (n == 0) {
        out.mean = 0.0;
        out.p95 = out.p99 = out.maxVal = 0;
        out.saturated = 0.0;
        return 0;
    }

    std::array<uint32_t, 256> hist{};
    uint64_t sum = 0;
    uint8_t maxV = 0;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t v = raw[i];
        hist[v]++;
        sum += v;
        if (v > maxV) maxV = v;
    }
    out.mean = double(sum) / double(n);
    out.maxVal = maxV;

    auto percentile = [&](double p) -> uint8_t {
        const uint64_t target = static_cast<uint64_t>(double(n) * p);
        uint64_t acc = 0;
        for (int i = 0; i < 256; ++i) {
            acc += hist[size_t(i)];
            if (acc >= target) return static_cast<uint8_t>(i);
        }
        return 255;
    };

    const uint8_t p02 = percentile(0.02);
    out.p95 = percentile(0.95);
    out.p99 = percentile(0.99);
    out.saturated = double(hist[253] + hist[254] + hist[255]) / double(n);
    return p02;
}

void copyAndNormalizeIrFrame(const uint8_t *raw, uint32_t width, uint32_t height, uint8_t p02, IrFrame &out) {
    const size_t n = size_t(width) * size_t(height);
    out.raw.resize(n);
    out.normalized.resize(n);
    if (n == 0) return;
    std::memcpy(out.raw.data(), raw, n);

    // Percentile stretch, then a logarithmic curve. Glasses, forehead and nose reflect the IR LED straight back, so
    // p99 is often 255 while the face itself sits at 20..90; a straight line would leave the face nearly black.
    const float lo = float(p02);
    const float hi = std::max(lo + 16.0f, float(std::max<uint8_t>(out.p99, out.p95)));
    const float invSpan = 1.0f / (hi - lo);
    const float invLogNorm = 1.0f / std::log1p(kToneCurve);

    std::array<uint8_t, 256> lut{};
    for (int i = 0; i < 256; ++i) {
        float t = (float(i) - lo) * invSpan;
        t = std::clamp(t, 0.0f, 1.0f);
        t = std::log1p(kToneCurve * t) * invLogNorm;
        lut[size_t(i)] = static_cast<uint8_t>(std::clamp(std::lround(t * 255.0f), 0L, 255L));
    }
    uint8_t *dst = out.normalized.data();
    for (size_t i = 0; i < n; ++i) {
        dst[i] = lut[raw[i]];
    }
}

} // namespace

void analyzeAndNormalizeIrFrame(const uint8_t *raw, uint32_t width, uint32_t height, IrFrame &out) {
    const uint8_t p02 = analyzeIrStats(raw, width, height, out);
    copyAndNormalizeIrFrame(raw, width, height, p02, out);
}

std::vector<uint8_t> equalizeLocalContrast(const uint8_t *grey, uint32_t width, uint32_t height) {
    constexpr int kTiles = 8;
    constexpr float kClip = 3.0f; // times the count of an even histogram
    std::vector<uint8_t> out(size_t(width) * height);
    if (width < kTiles || height < kTiles) {
        std::copy_n(grey, out.size(), out.begin());
        return out;
    }

    std::vector<std::array<float, 256>> luts(kTiles * kTiles);
    for (int ty = 0; ty < kTiles; ++ty) {
        const uint32_t y0 = height * uint32_t(ty) / kTiles, y1 = height * uint32_t(ty + 1) / kTiles;
        for (int tx = 0; tx < kTiles; ++tx) {
            const uint32_t x0 = width * uint32_t(tx) / kTiles, x1 = width * uint32_t(tx + 1) / kTiles;
            std::array<float, 256> hist{};
            for (uint32_t y = y0; y < y1; ++y) {
                for (uint32_t x = x0; x < x1; ++x) hist[grey[size_t(y) * width + x]] += 1.0f;
            }
            const float count = float((x1 - x0) * (y1 - y0));
            const float limit = std::max(1.0f, kClip * count / 256.0f);
            float excess = 0.0f;
            for (float &bin : hist) {
                if (bin > limit) {
                    excess += bin - limit;
                    bin = limit;
                }
            }
            float sum = 0.0f;
            auto &lut = luts[size_t(ty * kTiles + tx)];
            for (size_t i = 0; i < 256; ++i) {
                sum += hist[i] + excess / 256.0f;
                lut[i] = sum * 255.0f / count;
            }
        }
    }

    const float tileW = float(width) / kTiles, tileH = float(height) / kTiles;
    const float invTileW = 1.0f / tileW, invTileH = 1.0f / tileH;
    std::vector<int> tx0Lut(width), tx1Lut(width);
    std::vector<float> wxLut(width);
    for (uint32_t x = 0; x < width; ++x) {
        const float fx = std::clamp((float(x) + 0.5f) * invTileW - 0.5f, 0.0f, float(kTiles - 1));
        const int tx0 = int(fx);
        tx0Lut[x] = tx0;
        tx1Lut[x] = std::min(tx0 + 1, kTiles - 1);
        wxLut[x] = fx - float(tx0);
    }
    for (uint32_t y = 0; y < height; ++y) {
        const float fy = std::clamp((float(y) + 0.5f) * invTileH - 0.5f, 0.0f, float(kTiles - 1));
        const int ty0 = int(fy), ty1 = std::min(ty0 + 1, kTiles - 1);
        const float wy = fy - float(ty0);
        const float invWy = 1.0f - wy;
        const auto *rowLut0 = luts.data() + size_t(ty0 * kTiles);
        const auto *rowLut1 = luts.data() + size_t(ty1 * kTiles);
        const uint8_t *inRow = grey + size_t(y) * width;
        uint8_t *outRow = out.data() + size_t(y) * width;
        for (uint32_t x = 0; x < width; ++x) {
            const int tx0 = tx0Lut[x], tx1 = tx1Lut[x];
            const float wx = wxLut[x];
            const float invWx = 1.0f - wx;
            const size_t v = inRow[x];
            const float top = rowLut0[tx0][v] * invWx + rowLut0[tx1][v] * wx;
            const float low = rowLut1[tx0][v] * invWx + rowLut1[tx1][v] * wx;
            outRow[x] = uint8_t(std::clamp(top * invWy + low * wy, 0.0f, 255.0f));
        }
    }
    return out;
}

std::vector<uint8_t> downsampleGrey(const uint8_t *grey, uint32_t width, uint32_t height, uint32_t side) {
    std::vector<uint8_t> out(size_t(side) * side, 0);
    if (side == 0 || width < side || height < side) return out;
    for (uint32_t ty = 0; ty < side; ++ty) {
        const uint32_t y0 = height * ty / side, y1 = height * (ty + 1) / side;
        for (uint32_t tx = 0; tx < side; ++tx) {
            const uint32_t x0 = width * tx / side, x1 = width * (tx + 1) / side;
            uint32_t sum = 0;
            for (uint32_t y = y0; y < y1; ++y) {
                for (uint32_t x = x0; x < x1; ++x) sum += grey[size_t(y) * width + x];
            }
            out[size_t(ty) * side + tx] = uint8_t(sum / ((y1 - y0) * (x1 - x0)));
        }
    }
    return out;
}

void StrobeFilter::reset() {
    darkCount_ = 0;
    darkMeanEma_ = 0.0;
    darkP99Ema_ = 0.0;
}

bool StrobeFilter::accept(IrFrame &frame) {
    // Very dark frame (IR-OFF in strobed hardware, or covered camera)
    const bool isDark = (frame.mean < 2.2 && frame.p99 < 22) || frame.p99 < 14;
    if (isDark) {
        ++darkCount_;
        darkMeanEma_ = (darkCount_ == 1) ? frame.mean : (0.7 * darkMeanEma_ + 0.3 * frame.mean);
        darkP99Ema_ = (darkCount_ == 1) ? double(frame.p99) : (0.7 * darkP99Ema_ + 0.3 * double(frame.p99));
        frame.strobedCamera = true;
        frame.activeDelta = 0.0;
        frame.activeP99Delta = 0.0;
        return false;
    }

    const bool hasStrobe = darkCount_ > 0;
    frame.strobedCamera = hasStrobe;
    frame.activeDelta = hasStrobe ? std::max(0.0, frame.mean - darkMeanEma_) : frame.mean;
    frame.activeP99Delta = hasStrobe ? std::max(0.0, double(frame.p99) - darkP99Ema_) : double(frame.p99);

    // Every lit frame counts, including short exposures and pitch-black room frames where 90% of the background is 0
    // and only the user's face reflects the 850nm IR LED.
    if (frame.p99 < 22) return false;

    // Anti-spoof check when hardware strobing is observed: IR-ON must clearly exceed IR-OFF in mean OR face peak (p99).
    if (hasStrobe && frame.activeDelta < 1.0 && frame.activeP99Delta < 16.0) return false;

    return true;
}

IrCamera::~IrCamera() {
    close();
}

bool IrCamera::open(const std::string &devicePath, std::string *errorOut) {
    close();

    auto discovered = discoverIrCamera(devicePath);
    if (!discovered) {
        if (errorOut) *errorOut = "IR camera not found";
        return false;
    }

    fd_ = ::open(discovered->devicePath.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) {
        if (errorOut) *errorOut = std::string("failed to open ") + discovered->devicePath + ": " + std::strerror(errno);
        return false;
    }

    v4l2_format fmt{};
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(fd_, VIDIOC_G_FMT, &fmt) < 0) {
        if (errorOut) *errorOut = "VIDIOC_G_FMT failed";
        close();
        return false;
    }

    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_GREY;
    if (xioctl(fd_, VIDIOC_S_FMT, &fmt) < 0 || fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_GREY) {
        if (errorOut) *errorOut = "failed to configure GREY pixel format";
        close();
        return false;
    }

    if (fmt.fmt.pix.width == 0 || fmt.fmt.pix.height == 0) {
        if (errorOut) *errorOut = "the camera reports an empty picture";
        close();
        return false;
    }

    info_ = *discovered;
    info_.width = fmt.fmt.pix.width;
    info_.height = fmt.fmt.pix.height;
    info_.isGreyscale = true;

    v4l2_requestbuffers req{};
    req.count = 4;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (xioctl(fd_, VIDIOC_REQBUFS, &req) < 0 || req.count < 2) {
        if (errorOut) *errorOut = "VIDIOC_REQBUFS failed";
        close();
        return false;
    }

    buffers_.resize(req.count);
    for (uint32_t i = 0; i < req.count; ++i) {
        v4l2_buffer buf{};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (xioctl(fd_, VIDIOC_QUERYBUF, &buf) < 0) {
            if (errorOut) *errorOut = "VIDIOC_QUERYBUF failed";
            close();
            return false;
        }
        void *mapped = mmap(nullptr, buf.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, buf.m.offset);
        if (mapped == MAP_FAILED) {
            if (errorOut) *errorOut = "mmap failed";
            close();
            return false;
        }
        buffers_[i] = {mapped, buf.length};
        if (xioctl(fd_, VIDIOC_QBUF, &buf) < 0) {
            if (errorOut) *errorOut = "VIDIOC_QBUF failed";
            close();
            return false;
        }
    }

    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (xioctl(fd_, VIDIOC_STREAMON, &type) < 0) {
        if (errorOut) *errorOut = std::string("VIDIOC_STREAMON failed: ") + std::strerror(errno);
        close();
        return false;
    }
    streaming_ = true;
    lost_ = false;
    strobe_.reset();
    counters_ = {};
    return true;
}

void IrCamera::close() {
    if (fd_ >= 0 && streaming_) {
        v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        xioctl(fd_, VIDIOC_STREAMOFF, &type);
        streaming_ = false;
    }
    for (auto &b : buffers_) {
        if (b.data && b.data != MAP_FAILED) munmap(b.data, b.length);
    }
    buffers_.clear();
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool IrCamera::captureUsableFrame(int timeoutMs, IrFrame &out, const std::atomic<bool> *cancel) {
    if (fd_ < 0 || !streaming_) return false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    const size_t expectedBytes = size_t(info_.width) * size_t(info_.height);

    while (true) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return false;
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return false;

        const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
        const int sliceMs = static_cast<int>(std::min<long long>(remainingMs, 50));

        pollfd pfd{};
        pfd.fd = fd_;
        pfd.events = POLLIN;
        const int pr = poll(&pfd, 1, std::max(1, sliceMs));
        if (pr < 0) {
            if (errno == EINTR) continue;
            lost_ = true;
            return false;
        }
        if (pr == 0) continue;

        v4l2_buffer buf{};
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        if (xioctl(fd_, VIDIOC_DQBUF, &buf) < 0) {
            // Of a camera that is gone poll() reports an error at once, and would do so again and again
            if (errno == EAGAIN && (pfd.revents & POLLIN)) continue;
            lost_ = true;
            return false;
        }

        const bool valid = buf.index < buffers_.size() && !(buf.flags & V4L2_BUF_FLAG_ERROR) &&
                           buf.bytesused >= expectedBytes && buffers_[buf.index].length >= expectedBytes;
        bool accepted = false;
        if (valid) {
            const auto *rawPtr = static_cast<const uint8_t *>(buffers_[buf.index].data);
            // Filter dark strobe frames BEFORE copying raw pixels or computing log1p tone-mapping.
            const uint8_t p02 = analyzeIrStats(rawPtr, info_.width, info_.height, out);
            if (strobe_.accept(out)) {
                copyAndNormalizeIrFrame(rawPtr, info_.width, info_.height, p02, out);
                accepted = true;
            }
        }

        if (xioctl(fd_, VIDIOC_QBUF, &buf) < 0) {
            lost_ = true;
            return false;
        }

        ++counters_.frames;
        if (!valid) {
            ++counters_.broken;
            continue;
        }
        if (accepted) {
            ++counters_.usable;
            return true;
        }
    }
}

std::optional<IrFrame> IrCamera::captureUsableFrame(int timeoutMs, const std::atomic<bool> *cancel) {
    IrFrame frame;
    if (!captureUsableFrame(timeoutMs, frame, cancel)) return std::nullopt;
    return frame;
}

} // namespace lumen_id
