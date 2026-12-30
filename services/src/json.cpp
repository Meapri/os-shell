#include "os_services/json.hpp"

#include <charconv>
#include <cmath>
#include <cstring>

namespace os_services {
namespace {

constexpr int kMaxDepth = 128;

void appendUtf8(std::string& out, uint32_t c) {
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

class Parser {
public:
    explicit Parser(std::string_view text) : p_(text.data()), end_(text.data() + text.size()) {}

    std::optional<Json> document() {
        Json value;
        if (!parseValue(value, 0)) return {};
        skipSpace();
        if (p_ != end_) return {};
        return value;
    }

private:
    inline void skipSpace() {
        if (p_ < end_ && static_cast<unsigned char>(*p_) > ' ') return;
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\n' || *p_ == '\r')) p_++;
    }

    bool literal(std::string_view word) {
        if (size_t(end_ - p_) < word.size() || std::memcmp(p_, word.data(), word.size()) != 0) return false;
        p_ += word.size();
        return true;
    }

    bool parseValue(Json& out, int depth) {
        skipSpace();
        if (p_ == end_ || depth > kMaxDepth) return false;
        switch (*p_) {
        case '{': return parseObject(out, depth);
        case '[': return parseArray(out, depth);
        case '"': {
            std::string s;
            if (!parseString(s)) return false;
            out = Json(std::move(s));
            return true;
        }
        case 't': out = Json(true); return literal("true");
        case 'f': out = Json(false); return literal("false");
        case 'n': out = Json(); return literal("null");
        default: return parseNumber(out);
        }
    }

    bool parseObject(Json& out, int depth) {
        p_++;
        Json::Object members;
        skipSpace();
        if (p_ < end_ && *p_ == '}') {
            p_++;
            out = Json(std::move(members));
            return true;
        }
        while (true) {
            skipSpace();
            if (p_ == end_ || *p_ != '"') return false;
            members.emplace_back();
            if (!parseString(members.back().first)) return false;
            skipSpace();
            if (p_ == end_ || *p_++ != ':') return false;
            if (!parseValue(members.back().second, depth + 1)) return false;
            skipSpace();
            if (p_ == end_) return false;
            const char c = *p_++;
            if (c == '}') break;
            if (c != ',') return false;
        }
        out = Json(std::move(members));
        return true;
    }

    bool parseArray(Json& out, int depth) {
        p_++;
        Json::Array items;
        skipSpace();
        if (p_ < end_ && *p_ == ']') {
            p_++;
            out = Json(std::move(items));
            return true;
        }
        while (true) {
            items.emplace_back();
            if (!parseValue(items.back(), depth + 1)) return false;
            skipSpace();
            if (p_ == end_) return false;
            const char c = *p_++;
            if (c == ']') break;
            if (c != ',') return false;
        }
        out = Json(std::move(items));
        return true;
    }

    bool hex4(uint32_t& out) {
        if (end_ - p_ < 4) return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const unsigned char c = static_cast<unsigned char>(p_[i]);
            uint32_t d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else return false;
            v = (v << 4) | d;
        }
        p_ += 4;
        out = v;
        return true;
    }

    bool parseString(std::string& out) {
        p_++;
        // Fast path: unescaped string (the 99.9% case)
        const char* run = p_;
        while (p_ < end_ && *p_ != '"' && *p_ != '\\') p_++;
        if (p_ == end_) return false;
        if (*p_ == '"') {
            out.assign(run, size_t(p_ - run));
            p_++;
            return true;
        }
        // Slow path: contains escapes
        out.assign(run, size_t(p_ - run));
        while (p_ < end_) {
            if (*p_ == '"') {
                p_++;
                return true;
            }
            if (*p_ != '\\') {
                run = p_;
                while (p_ < end_ && *p_ != '"' && *p_ != '\\') p_++;
                out.append(run, size_t(p_ - run));
                continue;
            }
            p_++;
            if (p_ == end_) return false;
            switch (const char c = *p_++) {
            case '"': case '\\': case '/': out += c; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t u;
                if (!hex4(u)) return false;
                if (u >= 0xD800 && u < 0xDC00) {
                    uint32_t low = 0;
                    if (end_ - p_ >= 6 && p_[0] == '\\' && p_[1] == 'u') {
                        const char* back = p_;
                        p_ += 2;
                        if (!hex4(low)) return false;
                        if (low >= 0xDC00 && low < 0xE000) {
                            u = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00);
                        } else {
                            p_ = back;
                            u = 0xFFFD;
                        }
                    } else {
                        u = 0xFFFD;
                    }
                } else if (u >= 0xDC00 && u < 0xE000) {
                    u = 0xFFFD;
                }
                appendUtf8(out, u);
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool parseNumber(Json& out) {
        const char* start = p_;
        if (*p_ != '-' && (*p_ < '0' || *p_ > '9')) return false;
        const bool neg = (*p_ == '-');
        if (neg) p_++;
        if (p_ < end_ && *p_ >= '0' && *p_ <= '9') {
            uint64_t acc = 0;
            int digits = 0;
            while (p_ < end_ && *p_ >= '0' && *p_ <= '9' && digits < 18) {
                acc = acc * 10 + uint64_t(*p_ - '0');
                p_++;
                digits++;
            }
            if (p_ == end_ || (*p_ != '.' && *p_ != 'e' && *p_ != 'E' && *p_ != '+' && *p_ != '-'
                               && (*p_ < '0' || *p_ > '9'))) {
                out = Json(neg ? -int64_t(acc) : int64_t(acc));
                return true;
            }
        }
        // Fallback for floats, >18-digit integers, or malformed sequences
        p_ = start;
        bool integral = true;
        while (p_ < end_) {
            const char c = *p_;
            if (c == '.' || c == 'e' || c == 'E') integral = false;
            else if (c != '-' && c != '+' && (c < '0' || c > '9')) break;
            p_++;
        }
        if (integral) {
            int64_t v;
            const auto [ptr, ec] = std::from_chars(start, p_, v);
            if (ec == std::errc{} && ptr == p_) {
                out = Json(v);
                return true;
            }
        }
        double d;
        const auto [ptr, ec] = std::from_chars(start, p_, d);
        if (ec != std::errc{} || ptr != p_) return false;
        out = Json(d);
        return true;
    }

    const char* p_;
    const char* end_;
};

void dumpString(std::string& out, const std::string& s) {
    static constexpr char kHex[] = "0123456789abcdef";
    out += '"';
    for (const char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                out += "\\u00";
                out += kHex[c >> 4 & 15];
                out += kHex[c & 15];
            } else {
                out += c;
            }
        }
    }
    out += '"';
}

const Json kNull;

} // namespace

std::optional<Json> Json::parse(std::string_view text) {
    return Parser(text).document();
}

std::string Json::dump() const {
    std::string out;
    const auto write = [&out](const auto& self, const Json& j) -> void {
        if (j.isNull()) {
            out += "null";
        } else if (const auto* b = std::get_if<bool>(&j.value_)) {
            out += *b ? "true" : "false";
        } else if (const auto* i = std::get_if<int64_t>(&j.value_)) {
            char buffer[32];
            const auto r = std::to_chars(buffer, buffer + sizeof buffer, *i);
            out.append(buffer, r.ptr);
        } else if (const auto* d = std::get_if<double>(&j.value_)) {
            if (!std::isfinite(*d)) {
                out += "null";
                return;
            }
            char buffer[32];
            const auto r = std::to_chars(buffer, buffer + sizeof buffer, *d);
            out.append(buffer, r.ptr);
        } else if (const auto* s = std::get_if<std::string>(&j.value_)) {
            dumpString(out, *s);
        } else if (const auto* a = std::get_if<Array>(&j.value_)) {
            out += '[';
            for (size_t n = 0; n < a->size(); n++) {
                if (n) out += ',';
                self(self, (*a)[n]);
            }
            out += ']';
        } else if (const auto* o = std::get_if<Object>(&j.value_)) {
            out += '{';
            for (size_t n = 0; n < o->size(); n++) {
                if (n) out += ',';
                dumpString(out, (*o)[n].first);
                out += ':';
                self(self, (*o)[n].second);
            }
            out += '}';
        }
    };
    write(write, *this);
    return out;
}

bool Json::boolean(bool fallback) const {
    const auto* v = std::get_if<bool>(&value_);
    return v ? *v : fallback;
}

int64_t Json::integer(int64_t fallback) const {
    if (const auto* v = std::get_if<int64_t>(&value_)) return *v;
    const auto* d = std::get_if<double>(&value_);
    return d && std::fabs(*d) < 9e18 ? int64_t(*d) : fallback;
}

double Json::number(double fallback) const {
    if (const auto* v = std::get_if<double>(&value_)) return *v;
    const auto* i = std::get_if<int64_t>(&value_);
    return i ? double(*i) : fallback;
}

std::string Json::string(std::string fallback) const {
    const auto* v = std::get_if<std::string>(&value_);
    return v ? *v : fallback;
}

const Json::Array& Json::items() const {
    static const Array empty;
    const auto* v = std::get_if<Array>(&value_);
    return v ? *v : empty;
}

const Json::Object& Json::members() const {
    static const Object empty;
    const auto* v = std::get_if<Object>(&value_);
    return v ? *v : empty;
}

const Json& Json::operator[](std::string_view key) const {
    for (const auto& [k, v] : members())
        if (k == key) return v;
    return kNull;
}

bool Json::contains(std::string_view key) const {
    for (const auto& member : members())
        if (member.first == key) return true;
    return false;
}

Json& Json::set(std::string_view key, Json value) {
    if (!isObject()) value_ = Object{};
    auto& object = std::get<Object>(value_);
    for (auto& [k, v] : object) {
        if (k != key) continue;
        v = std::move(value);
        return *this;
    }
    object.emplace_back(std::string(key), std::move(value));
    return *this;
}

void Json::erase(std::string_view key) {
    if (auto* object = std::get_if<Object>(&value_))
        std::erase_if(*object, [key](const auto& member) { return member.first == key; });
}

void Json::push(Json value) {
    if (!isArray()) value_ = Array{};
    std::get<Array>(value_).push_back(std::move(value));
}

} // namespace os_services
