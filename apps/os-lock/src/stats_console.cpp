#include "stats_console.hpp"

#include <cstdio>

namespace os_lock {

bool answerStats(std::string_view command, uiui::wayland::WaylandApp &app, uiui::LinuxHost &host,
                 const LockScreenController &controller) {
    if (command.starts_with("stats")) {
        const auto &stats = host.surface().stats();
        std::printf("stats updates=%llu presents=%llu wakeups=%llu\n", static_cast<unsigned long long>(stats.updates),
                    static_cast<unsigned long long>(stats.presents),
                    static_cast<unsigned long long>(app.loop().stats().wakeups));
    } else if (command.starts_with("state")) {
        const auto s = controller.state();
        std::printf("state light=%d caps=%d checking=%d media=%d cooling=%d unlocked=%d menu=%d failures=%d dots=%zu wallpapers=%d glass=%s "
                    "lumenId=%s time=%s date=[%s] message=[%s] user=[%s]\n",
                    s.light, s.capsLock, s.checking, s.media, s.coolingDown, s.unlocked, s.powerMenu, s.failures, s.dots, s.wallpapers, s.lightGlass ? "light" : "dark",
                    s.lumenId.c_str(), s.time.c_str(), s.date.c_str(), s.message.c_str(), s.userName.c_str());
    } else if (command.starts_with("controls")) {
        for (const auto &[name, point] : controller.controls()) std::printf("control|%s|%.0f|%.0f\n", name.c_str(), point.x, point.y);
    } else {
        return false;
    }
    return true;
}

} // namespace os_lock
