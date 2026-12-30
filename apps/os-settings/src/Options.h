// The sections, and the command line that opens them.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>

// The first seven have a number on the command line. What came later has only a name.
enum class Section { Display, Network, Sound, Keyboard, Windows, Agent, Battery, Bluetooth, Trackpad, LumenId, About };

struct SectionInfo {
    Section section;
    const char *id;
    const char *symbol;
    const char *title;
};

inline constexpr std::array<SectionInfo, 11> kSections{{
    {Section::Display, "appearance", "display", "화면"},
    {Section::Network, "network", "wifi", "Wi-Fi"},
    {Section::Sound, "sound", "speaker.wave.2", "소리"},
    {Section::Keyboard, "input", "keyboard", "키보드"},
    {Section::Windows, "windows", "macwindow", "창"},
    {Section::Agent, "agent", "message", "에이전트"},
    {Section::Battery, "power", "battery.100", "배터리"},
    {Section::Bluetooth, "bluetooth", "bluetooth", "블루투스"},
    {Section::Trackpad, "trackpad", "hand.tap", "트랙패드"},
    {Section::LumenId, "lumen", "viewfinder", "Lumen ID"},
    {Section::About, "about", "laptopcomputer", "이 컴퓨터"},
}};
inline constexpr size_t kNumberedSections = 7;

inline const SectionInfo &infoOf(Section section) { return kSections[size_t(section)]; }

// As they are listed: what is on the screen, what it is connected to, what it is worked with, and the machine
struct ListedSection {
    Section section;
    bool startsGroup = false;
};
inline constexpr std::array<ListedSection, kSections.size()> kList{{
    {Section::Display}, {Section::Windows},
    {Section::Network, true}, {Section::Bluetooth}, {Section::Sound},
    {Section::Trackpad, true}, {Section::Keyboard},
    {Section::LumenId, true}, {Section::Battery}, {Section::Agent}, {Section::About},
}};

// "0" to "6", or an id. "display" is the first one, too.
std::optional<Section> parseSection(std::string_view text);
// The next one in the list. Wraps around at both ends.
Section sectionAfter(Section section, int step);

// What a machine is called in short: "HP OmniBook 5 Laptop 14-mh0xxx" is an "OmniBook 5"
std::string shortModelName(std::string_view productName);

struct Options {
    std::optional<bool> dark; // --dark or --light; otherwise the desktop's theme
    std::optional<Section> section;
    bool toggle = false;
    bool stats = false;
    bool help = false;

    // On failure `error` says what is wrong
    static std::optional<Options> parse(int argc, const char *const *argv, std::string &error);
};

extern const char *const kUsage;
