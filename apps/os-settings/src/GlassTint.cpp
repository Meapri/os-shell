#include "GlassTint.h"
#include "os_services/paths.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

double parseGlassTint(std::string_view text) {
    text = os_services::trim(text);
    double value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::fixed);
    if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value)) return kDefaultGlassTint;
    return std::clamp(value, 0., 1.);
}

std::string glassTintText(double value) {
    if (!std::isfinite(value)) value = kDefaultGlassTint;
    // Not printf, which writes a comma in some locales
    char buffer[8];
    const auto end = std::to_chars(buffer, buffer + sizeof(buffer), std::clamp(value, 0., 1.) + 0., std::chars_format::fixed, 2).ptr;
    return {buffer, end};
}

std::string glassTintPath() { return os_services::paths::stateDir() + "/glass-tint"; }

double readGlassTint(const std::string &path) { return parseGlassTint(os_services::readFile(path).value_or("")); }

bool writeGlassTint(const std::string &path, double value) {
    return os_services::writeFileAtomic(path, glassTintText(value) + "\n");
}

std::string glassTintLua(double value) {
    return "if hl.plugin.lumen_glass then hl.plugin.lumen_glass.configure({ glass_tint = " + glassTintText(value) + " }) end";
}

GlassTintSender::~GlassTintSender() {
    if (wanted_ && *wanted_ != sent_) send_(*wanted_, [] {});
}

void GlassTintSender::set(double value) {
    wanted_ = glassTintLua(value);
    pump();
}

void GlassTintSender::pump() {
    if (busy_ || !wanted_) return;
    auto next = *std::exchange(wanted_, {});
    if (next == sent_) return;
    sent_ = next;
    busy_ = true;
    send_(next, [this] {
        busy_ = false;
        pump();
    });
}
