#include "rgba_image.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace os_shell::agent {
namespace {

// Reads the picture where it is: RGBA8 in, the premultiplied BGRA8 a renderer asks for out.
class RgbaSource final : public ipr::ImageSource {
    public:
    explicit RgbaSource(os_services::ImagePtr picture) : picture_(std::move(picture)) {}

    ipr::Size pixelSize() const override {
        return {double(picture_->width), double(picture_->height)};
    }

    bool rasterize(
        size_t width, size_t height, ipr::Size contentSize, std::vector<uint8_t> &pixels
    ) const override {
        const auto columns = size_t(picture_->width);
        const auto rows = size_t(picture_->height);
        if (contentSize != pixelSize() || width < columns || height < rows || width > SIZE_MAX / 4 ||
            height > SIZE_MAX / (width * 4)) {
            return false;
        }
        pixels.assign(width * height * 4, 0);
        copy(0, 0, columns, rows, pixels.data(), width * 4);
        return true;
    }

    bool rasterizeRegion(ipr::Rect region, std::vector<uint8_t> &pixels) const override {
        const auto isWhole = [](double value) { return value >= 0 && value == std::floor(value); };
        const auto [origin, size] = region;
        if (!isWhole(origin.x) || !isWhole(origin.y) || !isWhole(size.width) || !isWhole(size.height) ||
            size.width < 1 || size.height < 1 || origin.x + size.width > picture_->width ||
            origin.y + size.height > picture_->height) {
            return false;
        }
        const auto width = size_t(size.width);
        const auto height = size_t(size.height);
        pixels.resize(width * height * 4);
        copy(size_t(origin.x), size_t(origin.y), width, height, pixels.data(), width * 4);
        return true;
    }

    private:
    void copy(size_t x, size_t y, size_t width, size_t height, uint8_t *out, size_t stride) const {
        const bool premultiplied = picture_->premultiplied;
        for (size_t row = 0; row < height; ++row) {
            const uint8_t *from = picture_->pixels.data() + ((y + row) * size_t(picture_->width) + x) * 4;
            uint8_t *to = out + row * stride;
            for (size_t column = 0; column < width; ++column, from += 4, to += 4) {
                const unsigned alpha = from[3];
                const auto channel = [&](unsigned value) {
                    return uint8_t(premultiplied ? value : (value * alpha + 127) / 255);
                };
                to[0] = channel(from[2]);
                to[1] = channel(from[1]);
                to[2] = channel(from[0]);
                to[3] = uint8_t(alpha);
            }
        }
    }

    os_services::ImagePtr picture_;
};

} // namespace

std::shared_ptr<const uiui::Image> imageFromRgba(const os_services::ImagePtr &picture, double scale) {
    if (!picture || picture->width <= 0 || picture->height <= 0 ||
        picture->pixels.size() < size_t(picture->width) * size_t(picture->height) * 4) {
        return nullptr;
    }
    return uiui::Image::fromSource(std::make_shared<RgbaSource>(picture), scale);
}

} // namespace os_shell::agent
