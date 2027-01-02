// Wallpaper-adaptive luminous translucent accent for light mode, derived from ~/.local/state/lumen-palette.json.
// Dark mode keeps crisp monochrome glass; light mode lifts the palette's dark primary into a clear, airy tinted glass hue
// so switches, sliders, progress bars and filled buttons feel sunlit and legible rather than washed-out grey.
#pragma once

#include "UiUi/Colors/Color.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>

namespace os_shell::accent {

struct Rgb {
    float r = 0.235f, g = 0.310f, b = 0.482f; // default Light Silk primary (#3c4f7b)
};

namespace detail {

inline float srgbToLinear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float linearToSrgb(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? 12.92f * c : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

inline Rgb lift(Rgb base, float targetY) {
    float lr = srgbToLinear(base.r), lg = srgbToLinear(base.g), lb = srgbToLinear(base.b);
    const float y = 0.2126f * lr + 0.7152f * lg + 0.0722f * lb;
    if (y > 1e-5f) {
        const float scale = std::clamp(targetY / y, 1.0f, 2.6f);
        lr = std::min(1.0f, lr * scale);
        lg = std::min(1.0f, lg * scale);
        lb = std::min(1.0f, lb * scale);
    }
    return {linearToSrgb(lr), linearToSrgb(lg), linearToSrgb(lb)};
}

inline bool parseHex(std::string_view text, Rgb &out) {
    if (text.size() < 7 || text[0] != '#') return false;
    auto nib = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    int vals[6];
    for (int i = 0; i < 6; ++i) {
        vals[i] = nib(text[size_t(i + 1)]);
        if (vals[i] < 0) return false;
    }
    out.r = float(vals[0] * 16 + vals[1]) / 255.0f;
    out.g = float(vals[2] * 16 + vals[3]) / 255.0f;
    out.b = float(vals[4] * 16 + vals[5]) / 255.0f;
    return true;
}

inline bool extractLightPrimary(std::string_view json, Rgb &out) {
    const size_t lightPos = json.find("\"light\"");
    if (lightPos == std::string_view::npos) return false;
    const size_t primPos = json.find("\"primary\"", lightPos);
    if (primPos == std::string_view::npos) return false;
    const size_t hashPos = json.find('#', primPos);
    if (hashPos == std::string_view::npos || hashPos - primPos > 32) return false;
    return parseHex(json.substr(hashPos), out);
}

inline std::string stateDir() {
    if (const char *xdg = std::getenv("XDG_STATE_HOME"); xdg && *xdg) return xdg;
    if (const char *home = std::getenv("HOME"); home && *home) return std::string(home) + "/.local/state";
    return {};
}

inline std::string readSmallFile(const std::string &path, size_t maxBytes) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return {};
    struct stat fst {};
    std::string buf;
    if (::fstat(fd, &fst) == 0 && S_ISREG(fst.st_mode) && fst.st_size > 0 && size_t(fst.st_size) <= maxBytes) {
        buf.resize(size_t(fst.st_size));
        const ssize_t n = ::read(fd, buf.data(), buf.size());
        if (n > 0) buf.resize(size_t(n));
        else buf.clear();
    }
    ::close(fd);
    return buf;
}

struct Snapshot {
    Rgb primary{};
    bool systemLight = true;
};

inline Snapshot loadSnapshot() {
    using Clock = std::chrono::steady_clock;
    static std::mutex mutex;
    static Clock::time_point lastCheck{};
    static bool checked = false;
    static dev_t palDev = 0, thDev = 0;
    static ino_t palIno = 0, thIno = 0;
    static time_t palMtime = 0, thMtime = 0;
    static long palMtimeNs = 0, thMtimeNs = 0;
    static Snapshot cached{};

    const std::lock_guard lock(mutex);
    const auto now = Clock::now();
    if (checked && now - lastCheck < std::chrono::seconds(1)) return cached;
    checked = true;
    lastCheck = now;

    const std::string dir = stateDir();
    if (dir.empty()) return cached;

    const std::string palPath = dir + "/lumen-palette.json";
    struct stat st {};
    if (::stat(palPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        palIno = 0;
        cached.primary = Rgb{};
    } else if (st.st_dev != palDev || st.st_ino != palIno || st.st_mtim.tv_sec != palMtime ||
               st.st_mtim.tv_nsec != palMtimeNs) {
        palDev = st.st_dev;
        palIno = st.st_ino;
        palMtime = st.st_mtim.tv_sec;
        palMtimeNs = st.st_mtim.tv_nsec;
        Rgb parsed;
        const std::string buf = readSmallFile(palPath, 16384);
        cached.primary = (!buf.empty() && extractLightPrimary(buf, parsed)) ? parsed : Rgb{};
    }

    const std::string thPath = dir + "/system-theme";
    struct stat tst {};
    if (::stat(thPath.c_str(), &tst) != 0 || !S_ISREG(tst.st_mode)) {
        thIno = 0;
        cached.systemLight = false;
    } else if (tst.st_dev != thDev || tst.st_ino != thIno || tst.st_mtim.tv_sec != thMtime ||
               tst.st_mtim.tv_nsec != thMtimeNs) {
        thDev = tst.st_dev;
        thIno = tst.st_ino;
        thMtime = tst.st_mtim.tv_sec;
        thMtimeNs = tst.st_mtim.tv_nsec;
        const std::string buf = readSmallFile(thPath, 64);
        cached.systemLight = buf.rfind("light", 0) == 0;
    }
    return cached;
}

} // namespace detail

// Clear translucent luminous tint for sliders, progress bars, and switches in light mode
inline uiui::Color lightPart(float alpha = 0.74f) {
    const Rgb c = detail::lift(detail::loadSnapshot().primary, 0.195f);
    return uiui::Color(c.r, c.g, c.b, alpha);
}

// Translucent luminous tint for Clear Liquid Glass controls: stays tinted in system light mode even when the glass
// chooses Dark/white-ink tone over a bright wallpaper, while keeping crisp monochrome in system dark mode.
inline uiui::Color glassPart(bool lightGlass) {
    const auto snap = detail::loadSnapshot();
    if (lightGlass) {
        const Rgb c = detail::lift(snap.primary, 0.195f);
        return uiui::Color(c.r, c.g, c.b, 0.74f);
    }
    if (snap.systemLight) {
        const Rgb c = detail::lift(snap.primary, 0.28f);
        return uiui::Color(c.r, c.g, c.b, 0.80f);
    }
    return uiui::Color::withWhite(1, 0.50f);
}

// Slightly richer translucent tint for filled action buttons with white ink on top
inline uiui::Color lightSolid(float alpha = 0.86f) {
    const Rgb c = detail::lift(detail::loadSnapshot().primary, 0.155f);
    return uiui::Color(c.r, c.g, c.b, alpha);
}

// Opaque equivalent of lightPart(0.76) over a white card (for UiUi Switch on opaque cards, where the off-track lies under it)
inline uiui::Color lightSwitchOn(float alpha = 0.76f) {
    const Rgb c = detail::lift(detail::loadSnapshot().primary, 0.195f);
    const float inv = 1.0f - alpha;
    return uiui::Color(c.r * alpha + inv, c.g * alpha + inv, c.b * alpha + inv, 1.0f);
}

// Subtle translucent selection wash (e.g. sidebar chosen row in light mode)
inline uiui::Color lightChosen(float alpha = 0.15f) {
    const Rgb c = detail::lift(detail::loadSnapshot().primary, 0.195f);
    return uiui::Color(c.r, c.g, c.b, alpha);
}

} // namespace os_shell::accent
