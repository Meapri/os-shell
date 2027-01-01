// The desktop's wallpaper, one's own picture or the silk, painted by the same code (os_shell::core::renderWallpaper), so
// that locking and unlocking change nothing behind the controls. Painted once per size, scale and appearance.
#pragma once

#include "UiUi/Views/ImageView/ImageView.h"

#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

namespace os_lock {

// The shade over the wallpaper, 0 to 1. On the desktop liquid-glass-engine lays it there, as deep as it finds the wallpaper to
// need, but not on what a lock shows: the lock paints it into its picture. These are the engine's own numbers for the silk, for
// where there is nobody to ask (Locker does), and for a change between light and dark behind the lock. A picture of one's own
// has one shade in both.
struct SilkShade {
    float onLight = .14f, onDark = 0;
    float of(bool light) const { return light ? onLight : onDark; }
};

// Pre-renders the initial wallpaper on a worker while Vulkan initializes, then moves the buffer out once
// (zero copy, zero retained CPU RAM).
class SilkPrefetch {
public:
    SilkPrefetch() = default;
    ~SilkPrefetch() { join(); }
    SilkPrefetch(const SilkPrefetch &) = delete;
    SilkPrefetch &operator=(const SilkPrefetch &) = delete;

    void start(int width, int height, bool light, float shade);
    bool take(int width, int height, bool light, float shade, std::vector<uint8_t> &out);
    void clear();

private:
    void join();
    std::thread worker_;
    int width_ = 0, height_ = 0;
    bool light_ = false;
    float shade_ = 0;
    std::vector<uint8_t> pixels_;
};

class SilkWallpaperView final : public uiui::View {
public:
    SilkWallpaperView();
    void assemble();
    void setPrefetch(std::shared_ptr<SilkPrefetch> prefetch) { prefetch_ = std::move(prefetch); }
    void setShade(SilkShade shade) { shade_ = shade; } // before the first layout
    int rasterizations() const { return rasterizations_; }

protected:
    void layoutSubviews() override;
    void traitCollectionDidChange(const uiui::TraitCollection &previous) override;

private:
    std::shared_ptr<uiui::ImageView> picture_ = std::make_shared<uiui::ImageView>();
    std::shared_ptr<SilkPrefetch> prefetch_;
    int width_ = 0, height_ = 0, rasterizations_ = 0;
    bool light_ = true;
    SilkShade shade_;
};

} // namespace os_lock
