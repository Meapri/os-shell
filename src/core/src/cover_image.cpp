#include "os_shell/core/cover_image.hpp"

#include "stripes.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace os_shell::core {
namespace {

double catmullRom(double x) {
    x = std::abs(x);
    return x < 1 ? (1.5 * x - 2.5) * x * x + 1 : x < 2 ? ((-.5 * x + 2.5) * x - 4) * x + 2 : 0;
}

// What each of `count` pixels takes from a line of `length`, from `origin` on, `step` for each: `taps` neighbours
struct Reach {
    int taps;
    std::vector<int> at;        // count * taps, all inside the line
    std::vector<float> weights; // the same, 1 in all for each pixel

    Reach(int count, int length, double origin, double step) {
        const double wide = std::max(1., step); // smaller than it is: the curve covers all that falls together
        taps = int(std::ceil(4 * wide)) + 1;
        at.reserve(size_t(count) * size_t(taps));
        weights.reserve(at.capacity());
        for (int i = 0; i < count; ++i) {
            const double centre = origin + (i + .5) * step - .5;
            const int first = int(std::ceil(centre - 2 * wide));
            double sum = 0;
            for (int k = 0; k < taps; ++k) sum += catmullRom((first + k - centre) / wide);
            for (int k = 0; k < taps; ++k) {
                at.push_back(std::clamp(first + k, 0, length - 1));
                weights.push_back(float(catmullRom((first + k - centre) / wide) / sum));
            }
        }
    }
};

} // namespace

bool renderCover(const ipr::ImageSource &picture, std::span<uint8_t> bgra, int width, int height, int stride) {
    const auto size = picture.pixelSize();
    const int fromWidth = int(size.width), fromHeight = int(size.height);
    if (width <= 0 || height <= 0 || fromWidth <= 0 || fromHeight <= 0 || stride < width * 4 ||
        bgra.size() < size_t(stride) * size_t(height - 1) + size_t(width) * 4) return false;
    std::vector<uint8_t> from;
    if (!picture.rasterize(size_t(fromWidth), size_t(fromHeight), size, from) ||
        from.size() < size_t(fromWidth) * size_t(fromHeight) * 4) return false;

    const double step = std::min(double(fromWidth) / width, double(fromHeight) / height);
    const Reach across(width, fromWidth, (fromWidth - width * step) / 2, step);
    const Reach down(height, fromHeight, (fromHeight - height * step) / 2, step);
    const int top = *std::ranges::min_element(down.at), rows = *std::ranges::max_element(down.at) + 1 - top;
    const bool parallel = int64_t(width) * height >= 512 * 512;

    const size_t line = size_t(width) * 4;
    std::vector<float> narrow(size_t(rows) * line);
    inStripes(rows, parallel, [&](int begin, int end) {
        for (int y = begin; y < end; ++y) {
            const uint8_t *in = from.data() + size_t(top + y) * size_t(fromWidth) * 4;
            float *out = narrow.data() + size_t(y) * line;
            const int *at = across.at.data();
            const float *weight = across.weights.data();
            for (int x = 0; x < width; ++x, out += 4) {
                float sum[4] = {};
                for (int k = 0; k < across.taps; ++k, ++at, ++weight) {
                    for (int c = 0; c < 4; ++c) sum[c] += *weight * in[*at * 4 + c];
                }
                std::copy_n(sum, 4, out);
            }
        }
    });
    // Source bitmap is no longer needed during the vertical pass; free it early to cut peak RSS.
    from.clear();
    from.shrink_to_fit();
    inStripes(height, parallel, [&](int begin, int end) {
        std::vector<float> sum(line);
        for (int y = begin; y < end; ++y) {
            std::ranges::fill(sum, 0.f);
            for (size_t k = size_t(y) * size_t(down.taps); k < size_t(y + 1) * size_t(down.taps); ++k) {
                const float weight = down.weights[k];
                if (weight == 0) continue;
                const float *in = narrow.data() + size_t(down.at[k] - top) * line;
                for (size_t i = 0; i < line; ++i) sum[i] += weight * in[i];
            }
            uint8_t *out = bgra.data() + size_t(y) * size_t(stride);
            for (size_t i = 0; i < line; i += 4) {
                const float alpha = std::clamp(sum[i + 3], 0.f, 255.f); // the curve swings over at hard edges
                for (size_t c = 0; c < 3; ++c) out[i + c] = uint8_t(std::clamp(sum[i + c], 0.f, alpha) + .5f);
                out[i + 3] = uint8_t(alpha + .5f);
            }
        }
    });
    return true;
}

} // namespace os_shell::core
