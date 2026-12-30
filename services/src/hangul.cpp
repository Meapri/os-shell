#include "os_services/hangul.hpp"

#include <clocale>
#include <cwctype>

namespace os_services {
namespace {

constexpr std::u32string_view kChoseong = U"ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ";
// Final consonants as they are typed: compound ones as two letters
constexpr std::u32string_view kJongseong[28] = {
    U"",   U"ㄱ", U"ㄲ", U"ㄱㅅ", U"ㄴ", U"ㄴㅈ", U"ㄴㅎ", U"ㄷ", U"ㄹ", U"ㄹㄱ", U"ㄹㅁ", U"ㄹㅂ", U"ㄹㅅ", U"ㄹㅌ",
    U"ㄹㅍ", U"ㄹㅎ", U"ㅁ", U"ㅂ", U"ㅂㅅ", U"ㅅ", U"ㅆ", U"ㅇ", U"ㅈ", U"ㅊ", U"ㅋ", U"ㅌ", U"ㅍ", U"ㅎ"};
constexpr std::u32string_view kBoundary = U" \t\n\r\f\v\u00A0-_.,:;/()&+";

constexpr char32_t kFirst = 0xAC00;
constexpr char32_t kLast = 0xD7A3;

bool isSyllable(char32_t c) { return c >= kFirst && c <= kLast; }
bool isChoseong(char32_t c) { return kChoseong.find(c) != kChoseong.npos; }

// `consonant` itself or any syllable that starts with it
bool startsWith(char32_t c, char32_t consonant) {
    if (c == consonant) return true;
    const char32_t start = kFirst + char32_t(kChoseong.find(consonant)) * 588;
    return c >= start && c < start + 588;
}

char32_t lower(char32_t c) {
    if (c < 0x80) return c >= U'A' && c <= U'Z' ? c + 32 : c;
    static const locale_t utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
    return utf8 ? char32_t(towlower_l(wint_t(c), utf8)) : c;
}

} // namespace

std::u32string utf8Decode(std::string_view text) {
    std::u32string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const auto b = static_cast<unsigned char>(text[i]);
        const int length = b < 0x80 ? 1 : b >= 0xC2 && b < 0xE0 ? 2 : b >= 0xE0 && b < 0xF0 ? 3 : b >= 0xF0 && b < 0xF5 ? 4 : 0;
        char32_t c = length == 1 ? b : length == 2 ? b & 0x1F : length == 3 ? b & 0x0F : b & 0x07;
        bool ok = length > 0 && i + size_t(length) <= text.size();
        for (int k = 1; ok && k < length; k++) {
            const auto next = static_cast<unsigned char>(text[i + size_t(k)]);
            ok = (next & 0xC0) == 0x80;
            c = c << 6 | (next & 0x3F);
        }
        out += ok ? c : U'\uFFFD';
        i += ok ? size_t(length) : 1;
    }
    return out;
}

std::string utf8Encode(std::u32string_view text) {
    std::string out;
    for (const char32_t c : text) {
        if (c < 0x80) {
            out += char(c);
        } else if (c < 0x800) {
            out += char(0xC0 | c >> 6);
            out += char(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += char(0xE0 | c >> 12);
            out += char(0x80 | (c >> 6 & 0x3F));
            out += char(0x80 | (c & 0x3F));
        } else {
            out += char(0xF0 | c >> 18);
            out += char(0x80 | (c >> 12 & 0x3F));
            out += char(0x80 | (c >> 6 & 0x3F));
            out += char(0x80 | (c & 0x3F));
        }
    }
    return out;
}

std::u32string normalizeForSearch(std::string_view text) {
    std::u32string out;
    for (const char32_t raw : utf8Decode(text)) {
        const char32_t c = lower(raw);
        if (!out.empty()) {
            char32_t& last = out.back();
            if (last >= 0x1100 && last < 0x1113 && c >= 0x1161 && c < 0x1176) {
                last = kFirst + ((last - 0x1100) * 21 + (c - 0x1161)) * 28;
                continue;
            }
            if (isSyllable(last) && (last - kFirst) % 28 == 0 && c > 0x11A7 && c < 0x11C3) {
                last += c - 0x11A7;
                continue;
            }
        }
        out += c;
    }
    return out;
}

char32_t choseongOf(char32_t c) {
    if (isSyllable(c)) return kChoseong[(c - kFirst) / 588];
    return isChoseong(c) ? c : 0;
}

std::string indexLetter(std::string_view name) {
    const std::u32string text = normalizeForSearch(name);
    if (text.empty()) return "#";
    const char32_t c = text[0];
    if (isSyllable(c)) return utf8Encode(std::u32string_view(&U"ㄱㄱㄴㄷㄷㄹㅁㅂㅂㅅㅅㅇㅈㅈㅊㅋㅌㅍㅎ"[(c - kFirst) / 588], 1));
    return c >= U'a' && c <= U'z' ? std::string(1, char(c - 32)) : "#";
}

bool nameLess(std::string_view a, std::string_view b) {
    const std::u32string x = normalizeForSearch(a), y = normalizeForSearch(b);
    const bool hangulX = !x.empty() && choseongOf(x[0]), hangulY = !y.empty() && choseongOf(y[0]);
    if (hangulX != hangulY) return hangulX;
    return x != y ? x < y : a < b;
}

bool TokenMatcher::matchesAt(const std::u32string& text, size_t at) const {
    if (at + token_.size() > text.size()) return false;
    for (size_t i = 0; i < token_.size(); i++) {
        const char32_t want = token_[i], have = text[at + i];
        if (isChoseong(want)) {
            if (!startsWith(have, want)) return false;
        } else if (isSyllable(want) && i + 1 == token_.size()) {
            const char32_t final = (want - kFirst) % 28, open = want - final;
            if (final == 0) return have >= open && have < open + 28;
            if (have == want) return true;
            // The final consonant may turn out to start the next syllable: "팡" on the way to "파이"
            const std::u32string_view tail = kJongseong[final];
            char32_t kept = 0;
            if (tail.size() > 1)
                while (kJongseong[kept] != tail.substr(0, 1)) kept++;
            return have == open + kept && at + i + 1 < text.size() && startsWith(text[at + i + 1], tail.back());
        } else if (want != have) {
            return false;
        }
    }
    return true;
}

int TokenMatcher::quality(const std::u32string& text) const {
    if (token_.empty() || text.empty()) return 0;
    if (matchesAt(text, 0)) return 3;
    int best = 0;
    for (size_t at = 1; at + token_.size() <= text.size(); at++) {
        if (!matchesAt(text, at)) continue;
        if (kBoundary.find(text[at - 1]) != kBoundary.npos) return 2;
        best = 1;
    }
    return best;
}

bool TokenMatcher::fuzzy(const std::u32string& text) const {
    if (token_.size() < 3) return false;
    const auto matches = [](char32_t want, char32_t have) {
        return isChoseong(want) ? startsWith(have, want) : want == have;
    };
    for (size_t start = 0; start < text.size(); start++) {
        if (start > 0 && kBoundary.find(text[start - 1]) == kBoundary.npos) continue;
        if (!matches(token_[0], text[start])) continue;
        size_t used = 1, at = start + 1;
        const size_t end = std::min(text.size(), start + token_.size() * 2);
        for (; at < end && used < token_.size(); at++)
            if (matches(token_[used], text[at])) used++;
        if (used == token_.size()) return true;
    }
    return false;
}

std::vector<TokenMatcher> searchTokens(std::string_view query) {
    std::vector<TokenMatcher> out;
    std::u32string token;
    for (const char32_t c : normalizeForSearch(query) + U" ") {
        if (c != U' ' && c != U'\t' && c != U'\n' && c != U'\u3000' && c != U'\u00A0') {
            token += c;
        } else if (!token.empty()) {
            out.emplace_back(std::move(token));
            token.clear();
        }
    }
    return out;
}

} // namespace os_services
