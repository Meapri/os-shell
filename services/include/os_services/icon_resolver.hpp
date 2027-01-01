// Freedesktop icon theme lookup and rasterisation to RGBA8 (SVG through librsvg, PNG through cairo).
#pragma once

#include "os_services/service.hpp"

#include <list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace os_services {

class IconResolver {
public:
    // An empty theme name follows gtk-3.0/settings.ini, which `system-theme` keeps current
    explicit IconResolver(std::string theme = {});

    const std::string& theme() const { return theme_; }
    // Re-reads the active theme. Returns true when it changed; cached icons are dropped then.
    bool reload();
    // Drops decoded RGBA buffers above the budget while keeping path and theme caches warm.
    void trimImages(size_t maxEntries = 16, size_t maxBytes = 512u << 10);
    void clearImages() { trimImages(0, 0); }

    // Path of an icon for a theme name, an absolute path or a file:// URI. Empty when there is none.
    // `extraDirs` are searched first (StatusNotifierItem.IconThemePath).
    std::string find(std::string_view icon, int size, int scale = 1, const std::vector<std::string>& extraDirs = {});

    // `size` is in physical pixels. Null when the icon is missing or unreadable. Icons that are not
    // square are centered on a transparent square.
    ImagePtr load(std::string_view icon, int size, Alpha alpha = Alpha::Premultiplied,
                  const std::vector<std::string>& extraDirs = {});
    // The first of several candidates that exists
    ImagePtr loadFirst(const std::vector<std::string>& icons, int size, Alpha alpha = Alpha::Premultiplied);

    static ImagePtr rasterizeFile(const std::string& path, int size, Alpha alpha = Alpha::Premultiplied);
    // Encoded PNG or SVG bytes
    static ImagePtr rasterizeData(std::string_view data, int size, Alpha alpha = Alpha::Premultiplied);
    static ImagePtr scale(const RgbaImage& image, int size, Alpha alpha = Alpha::Premultiplied);

    static std::string activeThemeName();

private:
    struct Directory {
        std::string path;
        int size = 0, scale = 1, minSize = 0, maxSize = 0, threshold = 2;
        enum class Type { Fixed, Scalable, Threshold } type = Type::Threshold;
        bool matches(int size, int scale) const;
        int distance(int size, int scale) const;
    };
    struct Theme {
        std::vector<Directory> directories; // absolute, existing
        std::vector<std::string> parents;
    };
    const Theme& themeData(const std::string& name);
    std::string findInThemes(const std::string& icon, int size, int scale);
    void collectThemes(const std::string& name, std::vector<std::string>& out);

    std::string requested_;
    std::string theme_;
    std::vector<std::string> baseDirs_;
    std::vector<std::string> themeOrder_;
    std::unordered_map<std::string, Theme> themes_;
    std::unordered_map<std::string, std::string> paths_;
    std::list<std::pair<std::string, ImagePtr>> images_; // most recently used first
    std::unordered_map<std::string, std::list<std::pair<std::string, ImagePtr>>::iterator> imageIndex_;
    size_t cachedBytes_ = 0;
};

} // namespace os_services
