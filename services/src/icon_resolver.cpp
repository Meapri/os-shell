#include "os_services/icon_resolver.hpp"

#include "os_services/paths.hpp"

#include <cairo.h>
#include <librsvg/rsvg.h>

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <unordered_map>

namespace os_services {
namespace {

constexpr size_t kImagesCached = 64;
constexpr size_t kMaxCachedBytes = 2u << 20; // 2 MiB decoded RGBA cache budget
constexpr size_t kMaxCachedPaths = 4096;
constexpr int kMaxSize = 2048;
constexpr uint64_t kMaxPngPixels = 40'000'000; // an 8K picture, 160 MB while it is scaled
constexpr const char* kExtensions[] = {".svg", ".png"};

struct SurfaceDeleter {
    void operator()(cairo_surface_t* s) const { cairo_surface_destroy(s); }
};
using Surface = std::unique_ptr<cairo_surface_t, SurfaceDeleter>;

int toInt(std::string_view text, int fallback) {
    text = trim(text);
    int value;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    return ec == std::errc{} ? value : fallback;
}

std::string makePathKey(std::string_view name, int size, int scale) {
    char suffix[32];
    suffix[0] = '\n';
    auto [p1, ec1] = std::to_chars(suffix + 1, suffix + sizeof(suffix) - 1, size);
    *p1++ = '@';
    auto [p2, ec2] = std::to_chars(p1, suffix + sizeof(suffix), scale);
    std::string key;
    key.reserve(name.size() + size_t(p2 - suffix));
    key.append(name);
    key.append(suffix, size_t(p2 - suffix));
    return key;
}

std::string makeImageKey(std::string_view path, int size, Alpha alpha) {
    char suffix[24];
    suffix[0] = '\n';
    auto [p1, ec] = std::to_chars(suffix + 1, suffix + sizeof(suffix) - 1, size);
    *p1++ = (alpha == Alpha::Straight ? 's' : 'p');
    std::string key;
    key.reserve(path.size() + size_t(p1 - suffix));
    key.append(path);
    key.append(suffix, size_t(p1 - suffix));
    return key;
}

// cairo keeps premultiplied BGRA in native-endian 32-bit words
ImagePtr toImage(cairo_surface_t* surface, Alpha alpha) {
    cairo_surface_flush(surface);
    auto image = std::make_shared<RgbaImage>();
    const int width = image->width = cairo_image_surface_get_width(surface);
    const int height = image->height = cairo_image_surface_get_height(surface);
    image->premultiplied = alpha == Alpha::Premultiplied;
    image->pixels.resize(size_t(width) * size_t(height) * 4);
    const uint8_t* source = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    uint8_t* out = image->pixels.data();
    if (alpha == Alpha::Premultiplied) {
        for (int y = 0; y < height; y++) {
            const uint8_t* row = source + ptrdiff_t(y) * stride;
            for (int x = 0; x < width; x++, out += 4) {
                uint32_t p;
                std::memcpy(&p, row + x * 4, 4);
                out[0] = uint8_t(p >> 16 & 255);
                out[1] = uint8_t(p >> 8 & 255);
                out[2] = uint8_t(p & 255);
                out[3] = uint8_t(p >> 24);
            }
        }
    } else {
        for (int y = 0; y < height; y++) {
            const uint8_t* row = source + ptrdiff_t(y) * stride;
            for (int x = 0; x < width; x++, out += 4) {
                uint32_t p;
                std::memcpy(&p, row + x * 4, 4);
                const uint32_t a = p >> 24;
                uint32_t r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
                if (a != 0 && a != 255) {
                    r = std::min(255u, (r * 255 + a / 2) / a);
                    g = std::min(255u, (g * 255 + a / 2) / a);
                    b = std::min(255u, (b * 255 + a / 2) / a);
                }
                out[0] = uint8_t(r);
                out[1] = uint8_t(g);
                out[2] = uint8_t(b);
                out[3] = uint8_t(a);
            }
        }
    }
    return image;
}

Surface square(int size) {
    Surface surface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size));
    if (cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS) return nullptr;
    return surface;
}

ImagePtr drawFitted(cairo_surface_t* source, int size, Alpha alpha) {
    const double w = cairo_image_surface_get_width(source), h = cairo_image_surface_get_height(source);
    Surface target = square(size);
    if (!target || w <= 0 || h <= 0) return nullptr;
    const double factor = std::min(size / w, size / h);
    cairo_t* cr = cairo_create(target.get());
    cairo_translate(cr, (size - w * factor) / 2, (size - h * factor) / 2);
    cairo_scale(cr, factor, factor);
    cairo_set_source_surface(cr, source, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), factor == 1 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_BEST);
    cairo_paint(cr);
    const bool ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(cr);
    return ok ? toImage(target.get(), alpha) : nullptr;
}

ImagePtr drawSvg(RsvgHandle* handle, int size, Alpha alpha) {
    Surface target = square(size);
    if (!target) return nullptr;
    cairo_t* cr = cairo_create(target.get());
    const RsvgRectangle viewport{0, 0, double(size), double(size)};
    const bool ok = rsvg_handle_render_document(handle, cr, &viewport, nullptr)
        && cairo_status(cr) == CAIRO_STATUS_SUCCESS;
    cairo_destroy(cr);
    return ok ? toImage(target.get(), alpha) : nullptr;
}

} // namespace

bool IconResolver::Directory::matches(int wanted, int wantedScale) const {
    if (scale != wantedScale) return false;
    switch (type) {
    case Type::Fixed: return wanted == size;
    case Type::Scalable: return wanted >= minSize && wanted <= maxSize;
    case Type::Threshold: return wanted >= size - threshold && wanted <= size + threshold;
    }
    return false;
}

int IconResolver::Directory::distance(int wanted, int wantedScale) const {
    const int target = wanted * wantedScale;
    int low = size, high = size;
    if (type == Type::Scalable) {
        low = minSize;
        high = maxSize;
    } else if (type == Type::Threshold) {
        low = size - threshold;
        high = size + threshold;
    }
    if (target < low * scale) return low * scale - target;
    if (target > high * scale) return target - high * scale;
    return 0;
}

IconResolver::IconResolver(std::string theme) : requested_(std::move(theme)) {
    theme_ = requested_.empty() ? activeThemeName() : requested_;
    baseDirs_.push_back(paths::home() + "/.icons");
    for (const std::string& dir : paths::dataDirs()) baseDirs_.push_back(dir + "/icons");
    std::erase_if(baseDirs_, [](const std::string& dir) { return !fileExists(dir); });
}

std::string IconResolver::activeThemeName() {
    for (const char* version : {"/gtk-3.0", "/gtk-4.0"}) {
        const auto text = readFile(paths::configDir() + version + "/settings.ini");
        if (!text) continue;
        std::string_view sv(*text);
        bool inSettings = false;
        while (!sv.empty()) {
            const size_t nl = sv.find('\n');
            const std::string_view line = trim(sv.substr(0, nl));
            sv.remove_prefix(nl == sv.npos ? sv.size() : nl + 1);
            if (line.empty() || line[0] == '#') continue;
            if (line[0] == '[') {
                const size_t close = line.find(']');
                inSettings = (close != line.npos ? line.substr(1, close - 1) : line.substr(1)) == "Settings";
                continue;
            }
            if (!inSettings) continue;
            const size_t eq = line.find('=');
            if (eq == line.npos) continue;
            if (trim(line.substr(0, eq)) != "gtk-icon-theme-name") continue;
            std::string_view val = trim(line.substr(eq + 1));
            if (val.size() > 1 && val.front() == '"' && val.back() == '"') val = val.substr(1, val.size() - 2);
            if (!val.empty()) return std::string(val);
            break;
        }
    }
    return "hicolor";
}

bool IconResolver::reload() {
    const std::string now = requested_.empty() ? activeThemeName() : requested_;
    // An app that was just installed may have brought the icon that was missing before
    std::erase_if(paths_, [](const auto& entry) { return entry.second.empty(); });
    themes_.clear();
    themeOrder_.clear();
    if (now == theme_) return false;
    theme_ = now;
    paths_.clear();
    images_.clear();
    imageIndex_.clear();
    cachedBytes_ = 0;
    return true;
}

void IconResolver::trimImages(size_t maxEntries, size_t maxBytes) {
    while (images_.size() > maxEntries || (cachedBytes_ > maxBytes && !images_.empty())) {
        cachedBytes_ -= images_.back().second->pixels.size();
        imageIndex_.erase(images_.back().first);
        images_.pop_back();
    }
}

const IconResolver::Theme& IconResolver::themeData(const std::string& name) {
    if (const auto it = themes_.find(name); it != themes_.end()) return it->second;
    Theme theme;
    std::optional<std::string> indexText;
    for (const std::string& base : baseDirs_) {
        indexText = readFile(base + "/" + name + "/index.theme");
        if (indexText) break;
    }
    if (!indexText) return themes_.emplace(name, std::move(theme)).first->second;

    // Zero-copy single-pass parse of index.theme
    struct RawDir {
        int size = 0, scale = 1, minSize = -1, maxSize = -1, threshold = 2;
        Directory::Type type = Directory::Type::Threshold;
    };
    std::string_view inherits, dirsList, scaledDirsList;
    std::unordered_map<std::string_view, RawDir> rawDirs;
    rawDirs.reserve(128);

    std::string_view sv(*indexText);
    bool inHeader = false;
    RawDir* currentDir = nullptr;
    while (!sv.empty()) {
        const size_t nl = sv.find('\n');
        const std::string_view line = trim(sv.substr(0, nl));
        sv.remove_prefix(nl == sv.npos ? sv.size() : nl + 1);
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            const size_t close = line.find(']');
            const std::string_view group = close != line.npos ? line.substr(1, close - 1) : line.substr(1);
            if (group == "Icon Theme") {
                inHeader = true;
                currentDir = nullptr;
            } else {
                inHeader = false;
                currentDir = &rawDirs[group];
            }
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == line.npos) continue;
        const std::string_view key = trim(line.substr(0, eq));
        const std::string_view val = trim(line.substr(eq + 1));
        if (inHeader) {
            if (key == "Inherits" && inherits.empty()) inherits = val;
            else if (key == "Directories" && dirsList.empty()) dirsList = val;
            else if (key == "ScaledDirectories" && scaledDirsList.empty()) scaledDirsList = val;
        } else if (currentDir) {
            if (key == "Size") currentDir->size = toInt(val, 0);
            else if (key == "Scale") currentDir->scale = toInt(val, 1);
            else if (key == "MinSize") currentDir->minSize = toInt(val, -1);
            else if (key == "MaxSize") currentDir->maxSize = toInt(val, -1);
            else if (key == "Threshold") currentDir->threshold = toInt(val, 2);
            else if (key == "Type") {
                currentDir->type = val == "Fixed"    ? Directory::Type::Fixed
                    : val == "Scalable"              ? Directory::Type::Scalable
                                                     : Directory::Type::Threshold;
            }
        }
    }

    auto forEachCsv = [](std::string_view csv, const auto& fn) {
        while (!csv.empty()) {
            const size_t comma = csv.find(',');
            const std::string_view item = trim(csv.substr(0, comma));
            if (!item.empty()) fn(item);
            if (comma == csv.npos) break;
            csv.remove_prefix(comma + 1);
        }
    };

    forEachCsv(inherits, [&](std::string_view parent) { theme.parents.emplace_back(parent); });

    std::string probe;
    auto addDirs = [&](std::string_view listSv) {
        forEachCsv(listSv, [&](std::string_view relative) {
            const auto it = rawDirs.find(relative);
            if (it == rawDirs.end() || it->second.size <= 0) return;
            const RawDir& rd = it->second;
            Directory dir;
            dir.size = rd.size;
            dir.scale = rd.scale;
            dir.minSize = rd.minSize >= 0 ? rd.minSize : rd.size;
            dir.maxSize = rd.maxSize >= 0 ? rd.maxSize : rd.size;
            dir.threshold = rd.threshold;
            dir.type = rd.type;
            for (const std::string& base : baseDirs_) {
                probe.clear();
                probe.reserve(base.size() + 2 + name.size() + relative.size());
                probe.append(base);
                probe.push_back('/');
                probe.append(name);
                probe.push_back('/');
                probe.append(relative);
                if (fileExists(probe)) {
                    dir.path = probe;
                    theme.directories.push_back(dir);
                }
            }
        });
    };
    addDirs(dirsList);
    addDirs(scaledDirsList);
    return themes_.emplace(name, std::move(theme)).first->second;
}

void IconResolver::collectThemes(const std::string& name, std::vector<std::string>& out) {
    if (std::find(out.begin(), out.end(), name) != out.end()) return;
    out.push_back(name);
    const std::vector<std::string> parents = themeData(name).parents;
    for (const std::string& parent : parents)
        if (parent != "hicolor") collectThemes(parent, out);
}

std::string IconResolver::findInThemes(const std::string& icon, int size, int scale) {
    if (themeOrder_.empty()) {
        collectThemes(theme_, themeOrder_);
        std::erase(themeOrder_, "hicolor");
        themeOrder_.push_back("hicolor"); // always the last resort
    }

    std::string probe;
    std::vector<std::pair<int, size_t>> fallback;
    for (const std::string& name : themeOrder_) {
        const auto& dirs = themeData(name).directories;
        fallback.clear();
        // Pass 1: exact size matches in theme order (return immediately on first hit)
        for (size_t i = 0; i < dirs.size(); ++i) {
            const Directory& dir = dirs[i];
            if (!dir.matches(size, scale)) {
                fallback.emplace_back(dir.distance(size, scale), i);
                continue;
            }
            for (const char* extension : kExtensions) {
                probe.clear();
                probe.reserve(dir.path.size() + 1 + icon.size() + 4);
                probe.append(dir.path);
                probe.push_back('/');
                probe.append(icon);
                probe.append(extension);
                if (fileExists(probe)) return probe;
            }
        }
        // Pass 2: nearest-size fallback, preserving theme directory order on equal distance
        std::stable_sort(fallback.begin(), fallback.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [dist, idx] : fallback) {
            const Directory& dir = dirs[idx];
            for (const char* extension : kExtensions) {
                probe.clear();
                probe.reserve(dir.path.size() + 1 + icon.size() + 4);
                probe.append(dir.path);
                probe.push_back('/');
                probe.append(icon);
                probe.append(extension);
                if (fileExists(probe)) return probe;
            }
        }
    }
    for (const std::string& dir : baseDirs_) {
        for (const char* extension : kExtensions) {
            probe.clear();
            probe.append(dir);
            probe.push_back('/');
            probe.append(icon);
            probe.append(extension);
            if (fileExists(probe)) return probe;
        }
    }
    for (const std::string& dir : paths::dataDirs()) {
        for (const char* extension : kExtensions) {
            probe.clear();
            probe.append(dir);
            probe.append("/pixmaps/");
            probe.append(icon);
            probe.append(extension);
            if (fileExists(probe)) return probe;
        }
    }
    return {};
}

std::string IconResolver::find(std::string_view icon, int size, int scale, const std::vector<std::string>& extraDirs) {
    if (icon.starts_with("file://")) {
        // Percent-decoding
        std::string path;
        icon.remove_prefix(7);
        path.reserve(icon.size());
        for (size_t i = 0; i < icon.size(); i++) {
            unsigned value = 0;
            if (icon[i] == '%' && i + 2 < icon.size()
                && std::from_chars(icon.data() + i + 1, icon.data() + i + 3, value, 16).ptr == icon.data() + i + 3) {
                path += char(value);
                i += 2;
            } else {
                path += icon[i];
            }
        }
        return fileExists(path) ? path : "";
    }
    if (icon.empty()) return {};
    if (icon.front() == '/') return fileExists(std::string(icon)) ? std::string(icon) : "";
    if (icon.find('/') != icon.npos) return {};

    std::string_view nameView = icon;
    for (const char* extension : {".png", ".svg", ".xpm"}) // some desktop files name the file
        if (nameView.ends_with(extension)) nameView.remove_suffix(4);

    if (!extraDirs.empty()) {
        const std::string name(nameView);
        for (const std::string& dir : extraDirs) {
            if (dir.empty()) continue;
            for (const char* extension : kExtensions)
                if (std::string path = dir + "/" + name + extension; fileExists(path)) return path;
            // An IconThemePath can also hold a whole hicolor tree
            std::string best;
            int bestDistance = INT_MAX;
            for (const int s : {16, 22, 24, 32, 48, 64, 128, 256, 512}) {
                for (const char* context : {"apps", "status"}) {
                    for (const char* extension : kExtensions) {
                        const std::string square = std::to_string(s) + "x" + std::to_string(s);
                        std::string path = dir + "/hicolor/" + square + "/" + context + "/" + name + extension;
                        if (std::abs(s - size * scale) < bestDistance && fileExists(path)) {
                            bestDistance = std::abs(s - size * scale);
                            best = std::move(path);
                        }
                    }
                }
            }
            if (!best.empty()) return best;
        }
    }

    std::string key = makePathKey(nameView, size, scale);
    if (const auto it = paths_.find(key); it != paths_.end()) return it->second;
    std::string name(nameView);
    std::string path = findInThemes(name, size, scale);
    // "network-wireless-signal-good" falls back to "network-wireless-signal", as in Qt and GTK
    for (std::string shorter = name; path.empty();) {
        const size_t dash = shorter.rfind('-');
        if (dash == shorter.npos || dash == 0) break;
        shorter.resize(dash);
        path = findInThemes(shorter, size, scale);
    }
    if (paths_.size() >= kMaxCachedPaths) paths_.clear();
    return paths_[std::move(key)] = path;
}

ImagePtr IconResolver::load(std::string_view icon, int size, Alpha alpha, const std::vector<std::string>& extraDirs) {
    if (size <= 0 || size > kMaxSize) return nullptr;
    const std::string path = find(icon, size, 1, extraDirs);
    if (path.empty()) return nullptr;
    std::string key = makeImageKey(path, size, alpha);
    if (const auto it = imageIndex_.find(key); it != imageIndex_.end()) {
        images_.splice(images_.begin(), images_, it->second);
        return it->second->second;
    }
    const ImagePtr image = rasterizeFile(path, size, alpha);
    if (!image) return nullptr;
    images_.emplace_front(key, image);
    imageIndex_[std::move(key)] = images_.begin();
    cachedBytes_ += image->pixels.size();
    // Enforce explicit bounded LRU: <= 64 icons AND <= 2 MiB decoded RGBA pixels
    while (images_.size() > kImagesCached || (cachedBytes_ > kMaxCachedBytes && images_.size() > 1)) {
        cachedBytes_ -= images_.back().second->pixels.size();
        imageIndex_.erase(images_.back().first);
        images_.pop_back();
    }
    return image;
}

ImagePtr IconResolver::loadFirst(const std::vector<std::string>& icons, int size, Alpha alpha) {
    for (const std::string& icon : icons)
        if (ImagePtr image = load(icon, size, alpha)) return image;
    return nullptr;
}

ImagePtr IconResolver::rasterizeFile(const std::string& path, int size, Alpha alpha) {
    if (size <= 0 || size > kMaxSize) return nullptr;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return nullptr; // a pipe or a device may never end
    if (path.ends_with(".svg") || path.ends_with(".svgz")) {
        // From the file and not from memory, so relative references inside it resolve
        GError* error = nullptr;
        RsvgHandle* handle = rsvg_handle_new_from_file(path.c_str(), &error);
        if (!handle) {
            g_clear_error(&error);
            return nullptr;
        }
        ImagePtr image = drawSvg(handle, size, alpha);
        g_object_unref(handle);
        return image;
    }
    const auto data = readFile(path);
    return data ? rasterizeData(*data, size, alpha) : nullptr;
}

ImagePtr IconResolver::rasterizeData(std::string_view data, int size, Alpha alpha) {
    if (size <= 0 || size > kMaxSize) return nullptr;
    if (data.starts_with("\x89PNG")) {
        // A few hundred bytes can unpack to gigabytes. The size is the first thing in the file.
        const auto number = [&data](size_t at) {
            uint32_t value = 0;
            for (size_t i = at; i < at + 4; i++) value = value << 8 | uint8_t(data[i]);
            return uint64_t(value);
        };
        if (data.size() < 24 || number(16) * number(20) > kMaxPngPixels) return nullptr;
        const auto read = [](void* closure, unsigned char* out, unsigned int length) {
            auto& left = *static_cast<std::string_view*>(closure);
            if (left.size() < length) return CAIRO_STATUS_READ_ERROR;
            std::memcpy(out, left.data(), length);
            left.remove_prefix(length);
            return CAIRO_STATUS_SUCCESS;
        };
        const Surface surface(cairo_image_surface_create_from_png_stream(read, &data));
        if (cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS) return nullptr;
        return drawFitted(surface.get(), size, alpha);
    }
    if (data.substr(0, 4096).find("<svg") == data.npos) return nullptr;
    GError* error = nullptr;
    RsvgHandle* handle = rsvg_handle_new_from_data(reinterpret_cast<const guint8*>(data.data()), data.size(), &error);
    if (!handle) {
        g_clear_error(&error);
        return nullptr;
    }
    ImagePtr image = drawSvg(handle, size, alpha);
    g_object_unref(handle);
    return image;
}

ImagePtr IconResolver::scale(const RgbaImage& image, int size, Alpha alpha) {
    if (image.empty() || size <= 0 || size > kMaxSize) return nullptr;
    const Surface source(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, image.width, image.height));
    if (cairo_surface_status(source.get()) != CAIRO_STATUS_SUCCESS) return nullptr;
    uint8_t* out = cairo_image_surface_get_data(source.get());
    const int stride = cairo_image_surface_get_stride(source.get());
    const uint8_t* in = image.pixels.data();
    for (int y = 0; y < image.height; y++) {
        for (int x = 0; x < image.width; x++, in += 4) {
            const uint32_t a = in[3];
            uint32_t r = in[0], g = in[1], b = in[2];
            if (!image.premultiplied) {
                r = (r * a + 127) / 255;
                g = (g * a + 127) / 255;
                b = (b * a + 127) / 255;
            }
            const uint32_t p = a << 24 | r << 16 | g << 8 | b;
            std::memcpy(out + ptrdiff_t(y) * stride + x * 4, &p, 4);
        }
    }
    cairo_surface_mark_dirty(source.get());
    return drawFitted(source.get(), size, alpha);
}

} // namespace os_services
