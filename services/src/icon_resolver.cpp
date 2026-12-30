#include "os_services/icon_resolver.hpp"

#include "os_services/paths.hpp"

#include <cairo.h>
#include <librsvg/rsvg.h>

#include <algorithm>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstring>
#include <map>

namespace os_services {
namespace {

constexpr size_t kImagesCached = 384;
constexpr int kMaxSize = 2048;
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

// Group -> key -> value of an index.theme or settings.ini
std::map<std::string, std::map<std::string, std::string>> parseIni(const std::string& text) {
    std::map<std::string, std::map<std::string, std::string>> out;
    std::string group;
    for (const std::string& raw : split(text, '\n')) {
        const std::string_view line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            group = line.substr(1, line.find(']') - 1);
        } else if (const size_t eq = line.find('='); eq != line.npos) {
            out[group].emplace(trim(line.substr(0, eq)), trim(line.substr(eq + 1)));
        }
    }
    return out;
}

// cairo keeps premultiplied BGRA in native-endian 32-bit words
ImagePtr toImage(cairo_surface_t* surface, Alpha alpha) {
    cairo_surface_flush(surface);
    auto image = std::make_shared<RgbaImage>();
    image->width = cairo_image_surface_get_width(surface);
    image->height = cairo_image_surface_get_height(surface);
    image->premultiplied = alpha == Alpha::Premultiplied;
    image->pixels.resize(size_t(image->width) * size_t(image->height) * 4);
    const uint8_t* source = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    uint8_t* out = image->pixels.data();
    for (int y = 0; y < image->height; y++) {
        for (int x = 0; x < image->width; x++, out += 4) {
            uint32_t p;
            std::memcpy(&p, source + ptrdiff_t(y) * stride + x * 4, 4);
            const uint32_t a = p >> 24;
            uint32_t r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
            if (alpha == Alpha::Straight && a != 0 && a != 255) {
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
        std::string name = parseIni(*text)["Settings"]["gtk-icon-theme-name"];
        if (name.size() > 1 && name.front() == '"' && name.back() == '"') name = name.substr(1, name.size() - 2);
        if (!name.empty()) return name;
    }
    return "hicolor";
}

bool IconResolver::reload() {
    const std::string now = requested_.empty() ? activeThemeName() : requested_;
    // An app that was just installed may have brought the icon that was missing before
    std::erase_if(paths_, [](const auto& entry) { return entry.second.empty(); });
    themes_.clear();
    if (now == theme_) return false;
    theme_ = now;
    paths_.clear();
    images_.clear();
    imageIndex_.clear();
    return true;
}

const IconResolver::Theme& IconResolver::themeData(const std::string& name) {
    if (const auto it = themes_.find(name); it != themes_.end()) return it->second;
    Theme theme;
    std::map<std::string, std::map<std::string, std::string>> index;
    for (const std::string& base : baseDirs_) {
        const auto text = readFile(base + "/" + name + "/index.theme");
        if (!text) continue;
        index = parseIni(*text);
        break;
    }
    auto& head = index["Icon Theme"];
    for (const std::string& parent : split(head["Inherits"], ','))
        if (const std::string_view trimmed = trim(parent); !trimmed.empty()) theme.parents.emplace_back(trimmed);
    for (const std::string& raw : split(head["Directories"] + "," + head["ScaledDirectories"], ',')) {
        const std::string relative(trim(raw));
        const auto group = index.find(relative);
        if (relative.empty() || group == index.end()) continue;
        auto& keys = group->second;
        Directory dir;
        dir.size = toInt(keys["Size"], 0);
        dir.scale = toInt(keys["Scale"], 1);
        dir.minSize = toInt(keys["MinSize"], dir.size);
        dir.maxSize = toInt(keys["MaxSize"], dir.size);
        dir.threshold = toInt(keys["Threshold"], 2);
        const std::string& type = keys["Type"];
        dir.type = type == "Fixed"  ? Directory::Type::Fixed
            : type == "Scalable" ? Directory::Type::Scalable
                                 : Directory::Type::Threshold;
        if (dir.size <= 0) continue;
        for (const std::string& base : baseDirs_) {
            dir.path = base + "/" + name + "/" + relative;
            if (fileExists(dir.path)) theme.directories.push_back(dir);
        }
    }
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
    std::vector<std::string> themes;
    collectThemes(theme_, themes);
    std::erase(themes, "hicolor");
    themes.push_back("hicolor"); // always the last resort
    for (const std::string& name : themes) {
        std::string best;
        int bestDistance = INT_MAX;
        for (const Directory& dir : themeData(name).directories) {
            // Size 0 stands for an exact match, which beats everything else
            const int distance = dir.matches(size, scale) ? -1 : dir.distance(size, scale);
            if (distance >= bestDistance) continue;
            for (const char* extension : kExtensions) {
                std::string path = dir.path + "/" + icon + extension;
                if (!fileExists(path)) continue;
                best = std::move(path);
                bestDistance = distance;
                break;
            }
            if (bestDistance < 0) return best;
        }
        if (!best.empty()) return best;
    }
    std::vector<std::string> loose = baseDirs_;
    for (const std::string& dir : paths::dataDirs()) loose.push_back(dir + "/pixmaps");
    for (const std::string& dir : loose)
        for (const char* extension : kExtensions)
            if (std::string path = dir + "/" + icon + extension; fileExists(path)) return path;
    return {};
}

std::string IconResolver::find(std::string_view icon, int size, int scale, const std::vector<std::string>& extraDirs) {
    if (icon.starts_with("file://")) {
        // Percent-decoding
        std::string path;
        icon.remove_prefix(7);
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

    std::string name(icon);
    for (const char* extension : {".png", ".svg", ".xpm"}) // some desktop files name the file
        if (name.ends_with(extension)) name.resize(name.size() - 4);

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

    const std::string key = name + '\n' + std::to_string(size) + '@' + std::to_string(scale);
    if (const auto it = paths_.find(key); it != paths_.end()) return it->second;
    std::string path = findInThemes(name, size, scale);
    // "network-wireless-signal-good" falls back to "network-wireless-signal", as in Qt and GTK
    for (std::string shorter = name; path.empty();) {
        const size_t dash = shorter.rfind('-');
        if (dash == shorter.npos || dash == 0) break;
        shorter.resize(dash);
        path = findInThemes(shorter, size, scale);
    }
    return paths_[key] = path;
}

ImagePtr IconResolver::load(std::string_view icon, int size, Alpha alpha, const std::vector<std::string>& extraDirs) {
    if (size <= 0 || size > kMaxSize) return nullptr;
    const std::string path = find(icon, size, 1, extraDirs);
    if (path.empty()) return nullptr;
    const std::string key = path + '\n' + std::to_string(size) + (alpha == Alpha::Straight ? "s" : "p");
    if (const auto it = imageIndex_.find(key); it != imageIndex_.end()) {
        images_.splice(images_.begin(), images_, it->second);
        return it->second->second;
    }
    const ImagePtr image = rasterizeFile(path, size, alpha);
    if (!image) return nullptr;
    images_.emplace_front(key, image);
    imageIndex_[key] = images_.begin();
    if (images_.size() > kImagesCached) {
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
