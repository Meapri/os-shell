#include "Options.h"
#include <algorithm>

const char *const kUsage =
    "usage: os-settings [--section ID] [--toggle] [--light | --dark] [--stats]\n"
    "\n"
    "  --section ID   0-6, or appearance, network, sound, input, windows, agent, power,\n"
    "                 bluetooth, trackpad, lumen, about\n"
    "  --toggle       closes the window when it is open\n"
    "  --light/--dark first appearance; without them it follows the desktop\n"
    "  --stats        for tests: prints launch times, reads stats, state, controls and quit from stdin\n"
    "\n"
    "Only one window exists. Another launch brings it to the front, at the section it names.\n";

std::optional<Section> parseSection(std::string_view text) {
    if (text.size() == 1 && text[0] >= '0' && text[0] < char('0' + kNumberedSections)) {
        return kSections[size_t(text[0] - '0')].section;
    }
    for (const auto &info : kSections) {
        if (text == info.id) return info.section;
    }
    return text == "display" ? std::optional(Section::Display) : std::nullopt;
}

Section sectionAfter(Section section, int step) {
    const int count = int(kList.size());
    const auto at = std::ranges::find(kList, section, &ListedSection::section) - kList.begin();
    return kList[size_t(((int(at) + step) % count + count) % count)].section;
}

std::string shortModelName(std::string_view name) {
    const auto trim = [](std::string_view text) {
        const auto from = text.find_first_not_of(" \t\n"), to = text.find_last_not_of(" \t\n");
        return from == text.npos ? std::string_view() : text.substr(from, to - from + 1);
    };
    name = trim(name);
    if (name.starts_with("HP ")) name = trim(name.substr(3));
    if (const auto kind = name.find(" Laptop"); kind != name.npos && kind > 0) name = trim(name.substr(0, kind));
    return std::string(name);
}

std::optional<Options> Options::parse(int argc, const char *const *argv, std::string &error) {
    Options options;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument = argv[index];
        if (argument == "--dark" || argument == "--light") {
            options.dark = argument == "--dark";
        } else if (argument == "--toggle") {
            options.toggle = true;
        } else if (argument == "--stats") {
            options.stats = true;
        } else if (argument == "--help" || argument == "-h") {
            options.help = true;
        } else if (argument == "--section" || argument.starts_with("--section=")) {
            std::string_view value;
            if (argument != "--section") {
                value = argument.substr(10);
            } else if (++index < argc) {
                value = argv[index];
            }
            options.section = parseSection(value);
            if (!options.section) {
                error = "unknown section: '" + std::string(value) + "'";
                return {};
            }
        } else {
            error = "unknown option: " + std::string(argument);
            return {};
        }
    }
    return options;
}
