#include "WindowButtons.h"
#include "os_services/paths.hpp"
#include <filesystem>
#include <vector>

namespace {
constexpr std::string_view kKey = "gtk-decoration-layout", kSection = "[Settings]";

bool setsLayout(std::string_view line) {
    line = os_services::trim(line);
    return line.starts_with(kKey) && os_services::trim(line.substr(kKey.size())).starts_with('=');
}
} // namespace

std::string buttonLayout(std::string_view corner) {
    return corner == "left" ? "close,minimize,maximize:" : ":minimize,maximize,close";
}

std::string withButtonLayout(std::string_view source, std::string_view layout) {
    const std::string entry = std::string(kKey) + "=" + std::string(layout);
    std::vector<std::string> lines = os_services::split(source, '\n');
    if (!lines.empty() && lines.back().empty()) lines.pop_back();
    bool found = false;
    for (auto &line : lines) {
        if (setsLayout(line)) line = entry, found = true;
    }
    if (!found) {
        size_t at = 0;
        while (at < lines.size() && os_services::trim(lines[at]) != kSection) ++at;
        if (at == lines.size()) lines.emplace_back(kSection);
        lines.insert(lines.begin() + long(at) + 1, entry);
    }
    std::string result;
    for (const auto &line : lines) result += line + "\n";
    return result;
}

bool writeButtonLayout(const std::string &configDir, std::string_view layout) {
    bool ok = true;
    for (const char *version : {"gtk-3.0", "gtk-4.0"}) {
        std::string path = configDir + "/" + version + "/settings.ini";
        std::error_code error;
        if (const auto real = std::filesystem::canonical(path, error); !error) path = real;
        const auto source = os_services::readFile(path);
        // Never over a file that is there but cannot be read
        if (!source && os_services::fileExists(path)) {
            ok = false;
            continue;
        }
        const std::string next = withButtonLayout(source.value_or(""), layout);
        if (source != next) ok = os_services::writeFileAtomic(path, next) && ok;
    }
    return ok;
}
