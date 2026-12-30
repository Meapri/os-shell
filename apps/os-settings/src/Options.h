// The sections, and the command line that opens them.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>

enum class Section { Appearance, Network, Sound, Input, Windows, Agent, Power };

struct SectionInfo {
    Section section;
    const char *id;
    const char *symbol;
    const char *title;
    const char *subtitle;
};

inline constexpr std::array<SectionInfo, 7> kSections{{
    {Section::Appearance, "appearance", "sun.max", "외관 · 화면", "테마, 화면 밝기, 작업 표시줄, 창 버튼을 조절해요"},
    {Section::Network, "network", "wifi", "네트워크 · 블루투스", "Wi-Fi와 블루투스 기기를 연결해요"},
    {Section::Sound, "sound", "speaker.wave.2", "소리", "출력 음량과 마이크를 조절해요"},
    {Section::Input, "input", "keyboard", "입력 · 한글 · 트랙패드", "한글 입력기, 트랙패드, 키보드 감각을 맞춰요"},
    // UiUi's Linux symbols have no rectangle.grid.2x2
    {Section::Windows, "windows", "square.grid.2x2", "창 · 멀티태스킹", "창 배치 방식을 고르고 조작법을 확인해요"},
    {Section::Agent, "agent", "sparkles", "에이전트", "엔진을 고르고, 에이전트가 한 일을 확인해요"},
    {Section::Power, "power", "bolt", "전원 · 시스템", "전원, 배터리, 시스템 정보를 확인해요"},
}};

inline const SectionInfo &infoOf(Section section) { return kSections[size_t(section)]; }

// "0" to "6", or an id. "display", the name in the Quickshell settings, is the first one.
std::optional<Section> parseSection(std::string_view text);
// Wraps around at both ends
Section sectionAfter(Section section, int step);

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
