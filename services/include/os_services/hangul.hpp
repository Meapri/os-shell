// Korean-aware text matching with the rules of Launcher.qml and StartMenu.qml: lone consonants match
// by 초성 ("ㄱㅅㄱ" finds 계산기) and the last syllable stays open while it is being composed ("팡" finds
// 파이어폭스).
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace os_services {

std::u32string utf8Decode(std::string_view text);
std::string utf8Encode(std::u32string_view text);
// Lower case, with decomposed Hangul (macOS file names) composed into syllables
std::u32string normalizeForSearch(std::string_view text);
// 초성 of a syllable or the consonant itself; 0 for anything else
char32_t choseongOf(char32_t c);
// Letter an app is filed under: ㄱ–ㅎ (ㄲ counts as ㄱ), A–Z, or "#"
std::string indexLetter(std::string_view name);
// Hangul first, then the rest, ignoring case
bool nameLess(std::string_view a, std::string_view b);

class TokenMatcher {
public:
    explicit TokenMatcher(std::u32string token) : token_(std::move(token)) {}

    // 3: prefix, 2: word boundary, 1: substring, 0: no match
    int quality(const std::u32string& text) const;
    // In-order match with small gaps, from a word start: "ㅍㅇㅍㅅ" finds 파이어폭스, "frfx" finds firefox
    bool fuzzy(const std::u32string& text) const;

private:
    bool matchesAt(const std::u32string& text, size_t at) const;
    std::u32string token_;
};

std::vector<TokenMatcher> searchTokens(std::string_view query);

} // namespace os_services
