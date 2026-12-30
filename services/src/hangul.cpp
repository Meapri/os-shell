#include "os_services/hangul.hpp"

#include <array>
#include <clocale>
#include <cstdint>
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

// O(1) choseong lookup for Compatibility Jamo consonants U+3131..U+314E
constexpr std::array<int8_t, 30> kChoseongMap = [] {
    std::array<int8_t, 30> m{};
    m.fill(-1);
    for (size_t i = 0; i < kChoseong.size(); ++i) m[kChoseong[i] - 0x3131] = int8_t(i);
    return m;
}();

struct JongseongSplit {
    uint8_t kept;
    char32_t tailChar;
    int8_t tailIdx;
};

constexpr std::array<JongseongSplit, 28> kJongseongSplit = [] {
    std::array<JongseongSplit, 28> t{};
    for (size_t f = 1; f < 28; ++f) {
        const std::u32string_view tail = kJongseong[f];
        uint8_t kept = 0;
        if (tail.size() > 1) {
            while (kJongseong[kept] != tail.substr(0, 1)) ++kept;
        }
        const char32_t tc = tail.back();
        const int8_t idx = (tc >= 0x3131 && tc <= 0x314E) ? kChoseongMap[tc - 0x3131] : -1;
        t[f] = {kept, tc, idx};
    }
    return t;
}();

constexpr std::array<uint8_t, 128> kAsciiBoundary = [] {
    std::array<uint8_t, 128> t{};
    for (const char32_t c : kBoundary)
        if (c < 128) t[c] = 1;
    return t;
}();

inline bool isSyllable(char32_t c) { return c >= kFirst && c <= kLast; }

inline int choseongIndex(char32_t c) {
    return (c >= 0x3131 && c <= 0x314E) ? kChoseongMap[c - 0x3131] : -1;
}

inline bool isBoundary(char32_t c) {
    return c < 128 ? kAsciiBoundary[c] != 0 : c == 0x00A0;
}

// `consonant` itself or any syllable that starts with it
inline bool startsWithIdx(char32_t c, char32_t consonant, int idx) {
    if (c == consonant) return true;
    const char32_t start = kFirst + char32_t(idx) * 588;
    return c >= start && c < start + 588;
}

inline char32_t lower(char32_t c) {
    if (c < 0x80) return c >= U'A' && c <= U'Z' ? c + 32 : c;
    // Hangul syllables and Jamo have no case; skip towlower_l
    if ((c >= kFirst && c <= kLast) || (c >= 0x3130 && c <= 0x318F) || (c >= 0x1100 && c <= 0x11FF)) return c;
    static const locale_t utf8 = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
    return utf8 ? char32_t(towlower_l(wint_t(c), utf8)) : c;
}

inline char32_t decodeOne(std::string_view text, size_t& i) {
    const auto b = static_cast<unsigned char>(text[i]);
    if (b < 0x80) {
        ++i;
        return b;
    }
    const int length = b >= 0xC2 && b < 0xE0 ? 2 : b >= 0xE0 && b < 0xF0 ? 3 : b >= 0xF0 && b < 0xF5 ? 4 : 0;
    char32_t c = length == 2 ? b & 0x1F : length == 3 ? b & 0x0F : b & 0x07;
    bool ok = length > 0 && i + size_t(length) <= text.size();
    for (int k = 1; ok && k < length; k++) {
        const auto next = static_cast<unsigned char>(text[i + size_t(k)]);
        ok = (next & 0xC0) == 0x80;
        c = c << 6 | (next & 0x3F);
    }
    i += ok ? size_t(length) : 1;
    return ok ? c : U'\uFFFD';
}

} // namespace

std::u32string utf8Decode(std::string_view text) {
    std::u32string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) out += decodeOne(text, i);
    return out;
}

std::string utf8Encode(std::u32string_view text) {
    std::string out;
    out.reserve(text.size());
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
    if (text.empty()) return out;
    // Fast path for ASCII-only strings (no Jamo composition possible)
    bool ascii = true;
    for (const unsigned char b : text) {
        if (b >= 0x80) {
            ascii = false;
            break;
        }
    }
    if (ascii) {
        out.resize(text.size());
        for (size_t i = 0; i < text.size(); ++i) {
            const unsigned char b = static_cast<unsigned char>(text[i]);
            out[i] = (b >= 'A' && b <= 'Z') ? char32_t(b + 32) : char32_t(b);
        }
        return out;
    }
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const char32_t c = lower(decodeOne(text, i));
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
    return choseongIndex(c) >= 0 ? c : 0;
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
    const size_t n = token_.size();
    if (at + n > text.size()) return false;
    const char32_t* tok = token_.data();
    const char32_t* txt = text.data() + at;
    for (size_t i = 0; i < n; ++i) {
        const char32_t want = tok[i], have = txt[i];
        const int idx = choseongIndex(want);
        if (idx >= 0) {
            if (!startsWithIdx(have, want, idx)) return false;
        } else if (i + 1 == n && isSyllable(want)) {
            const char32_t final = (want - kFirst) % 28, open = want - final;
            if (final == 0) return have >= open && have < open + 28;
            if (have == want) return true;
            // The final consonant may turn out to start the next syllable: "팡" on the way to "파이"
            const JongseongSplit& sp = kJongseongSplit[final];
            return have == open + sp.kept && at + i + 1 < text.size()
                && startsWithIdx(txt[i + 1], sp.tailChar, sp.tailIdx);
        } else if (want != have) {
            return false;
        }
    }
    return true;
}

int TokenMatcher::quality(const std::u32string& text) const {
    const size_t n = token_.size(), m = text.size();
    if (n == 0 || m < n) return 0;
    if (matchesAt(text, 0)) return 3;

    // Pre-decode the first token character to skip non-matching positions quickly
    const char32_t first = token_[0];
    const int firstCho = choseongIndex(first);
    const bool firstOpenSyl = (n == 1 && isSyllable(first));
    const char32_t firstStart = firstCho >= 0 ? kFirst + char32_t(firstCho) * 588 : 0;
    const char32_t* txt = text.data();
    const size_t maxAt = m - n;
    int best = 0;

    for (size_t at = 1; at <= maxAt; ++at) {
        const char32_t h = txt[at];
        if (firstCho >= 0) {
            if (h != first && (h < firstStart || h >= firstStart + 588)) continue;
        } else if (!firstOpenSyl) {
            if (h != first) continue;
        }
        if (n > 1 && !matchesAt(text, at)) continue;
        if (firstOpenSyl && !matchesAt(text, at)) continue;
        if (isBoundary(txt[at - 1])) return 2;
        best = 1;
    }
    return best;
}

bool TokenMatcher::fuzzy(const std::u32string& text) const {
    const size_t n = token_.size(), m = text.size();
    if (n < 3 || m < n) return false;
    const char32_t* tok = token_.data();
    const char32_t* txt = text.data();
    const char32_t first = tok[0];
    const int firstCho = choseongIndex(first);
    const char32_t firstStart = firstCho >= 0 ? kFirst + char32_t(firstCho) * 588 : 0;

    const auto matches = [](char32_t want, char32_t have) {
        const int idx = choseongIndex(want);
        return idx >= 0 ? startsWithIdx(have, want, idx) : want == have;
    };

    for (size_t start = 0; start < m; ++start) {
        if (start > 0 && !isBoundary(txt[start - 1])) continue;
        const char32_t h0 = txt[start];
        if (firstCho >= 0) {
            if (h0 != first && (h0 < firstStart || h0 >= firstStart + 588)) continue;
        } else if (h0 != first) {
            continue;
        }
        size_t used = 1;
        const size_t end = std::min(m, start + n * 2);
        for (size_t at = start + 1; at < end && used < n; ++at)
            if (matches(tok[used], txt[at])) ++used;
        if (used == n) return true;
    }
    return false;
}

std::vector<TokenMatcher> searchTokens(std::string_view query) {
    std::vector<TokenMatcher> out;
    const std::u32string norm = normalizeForSearch(query);
    std::u32string token;
    for (const char32_t c : norm) {
        if (c != U' ' && c != U'\t' && c != U'\n' && c != U'\u3000' && c != U'\u00A0') {
            token += c;
        } else if (!token.empty()) {
            out.emplace_back(std::move(token));
            token.clear();
        }
    }
    if (!token.empty()) out.emplace_back(std::move(token));
    return out;
}

} // namespace os_services
