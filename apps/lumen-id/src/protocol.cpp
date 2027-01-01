#include "protocol.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>

namespace lumen_id {

std::string jsonEscape(std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() + 8);
    for (char ch : text) {
        const auto uc = static_cast<unsigned char>(ch);
        switch (uc) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (uc < 0x20) {
                out += "\\u00";
                out.push_back(kHex[(uc >> 4) & 0x0f]);
                out.push_back(kHex[uc & 0x0f]);
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    return out;
}

std::string jsonQuote(std::string_view text) {
    return "\"" + jsonEscape(text) + "\"";
}

std::string base64Encode(const std::vector<uint8_t> &bytes) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        const size_t left = bytes.size() - i;
        const uint32_t v = uint32_t(bytes[i]) << 16 | (left > 1 ? uint32_t(bytes[i + 1]) << 8 : 0u) |
                           (left > 2 ? uint32_t(bytes[i + 2]) : 0u);
        out.push_back(kAlphabet[v >> 18 & 63]);
        out.push_back(kAlphabet[v >> 12 & 63]);
        out.push_back(left > 1 ? kAlphabet[v >> 6 & 63] : '=');
        out.push_back(left > 2 ? kAlphabet[v & 63] : '=');
    }
    return out;
}

namespace {

// Milliseconds until `deadline`, rounded up so that poll() does not spin through the last one; 0 when it has passed
int msUntil(std::chrono::steady_clock::time_point deadline) {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
    return int(std::clamp<long long>(left, 0, 1 << 30));
}

// The four digits after \u
std::optional<uint32_t> hex4(std::string_view text, size_t at) {
    uint32_t value = 0;
    if (at + 4 > text.size()) return std::nullopt;
    const auto [end, error] = std::from_chars(text.data() + at, text.data() + at + 4, value, 16);
    if (error != std::errc{} || end != text.data() + at + 4) return std::nullopt;
    return value;
}

void appendUtf8(std::string &out, uint32_t code) {
    if (code < 0x80) {
        out.push_back(char(code));
    } else if (code < 0x800) {
        out.push_back(char(0xC0 | code >> 6));
        out.push_back(char(0x80 | (code & 63)));
    } else if (code < 0x10000) {
        out.push_back(char(0xE0 | code >> 12));
        out.push_back(char(0x80 | (code >> 6 & 63)));
        out.push_back(char(0x80 | (code & 63)));
    } else {
        out.push_back(char(0xF0 | code >> 18));
        out.push_back(char(0x80 | (code >> 12 & 63)));
        out.push_back(char(0x80 | (code >> 6 & 63)));
        out.push_back(char(0x80 | (code & 63)));
    }
}

// Locates the value start position for a top-level key in a JSON object.
std::optional<size_t> findTopLevelValue(std::string_view json, std::string_view key) {
    const auto first = json.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos || json[first] != '{') return std::nullopt;
    int depth = 0;
    bool inStr = false;
    bool escape = false;
    size_t strStart = 0;
    for (size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (inStr) {
            if (escape) {
                escape = false;
            } else if (c == '\\') {
                escape = true;
            } else if (c == '"') {
                inStr = false;
                if (depth == 1) {
                    const std::string_view token = json.substr(strStart, i - strStart);
                    size_t j = i + 1;
                    while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
                    if (j < json.size() && json[j] == ':' && token == key) {
                        ++j;
                        while (j < json.size() && std::isspace(static_cast<unsigned char>(json[j]))) ++j;
                        if (j < json.size()) return j;
                    }
                }
            }
            continue;
        }
        if (c == '"') {
            inStr = true;
            strStart = i + 1;
        } else if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            --depth;
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<std::string> jsonGetString(std::string_view json, std::string_view key) {
    const auto pos = findTopLevelValue(json, key);
    if (!pos || *pos >= json.size() || json[*pos] != '"') return std::nullopt;
    std::string out;
    bool escape = false;
    for (size_t i = *pos + 1; i < json.size(); ++i) {
        const char c = json[i];
        if (escape) {
            switch (c) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                auto code = hex4(json, i + 1);
                if (!code || *code == 0) return std::nullopt;
                i += 4;
                if (*code >= 0xD800 && *code < 0xDC00) { // the first half of a pair
                    const auto low = json.substr(i + 1, 2) == "\\u" ? hex4(json, i + 3) : std::nullopt;
                    if (!low || *low < 0xDC00 || *low > 0xDFFF) return std::nullopt;
                    code = 0x10000 + ((*code - 0xD800) << 10) + (*low - 0xDC00);
                    i += 6;
                } else if (*code >= 0xDC00 && *code <= 0xDFFF) {
                    return std::nullopt;
                }
                appendUtf8(out, *code);
                break;
            }
            default: return std::nullopt;
            }
            escape = false;
        } else if (c == '\\') {
            escape = true;
        } else if (c == '"') {
            return out;
        } else {
            out.push_back(c);
        }
    }
    return std::nullopt;
}

std::optional<bool> jsonGetBool(std::string_view json, std::string_view key) {
    const auto pos = findTopLevelValue(json, key);
    if (!pos) return std::nullopt;
    const auto tail = json.substr(*pos);
    const auto word = tail.substr(0, tail.find_first_of(",}] \t\r\n"));
    if (word == "true") return true;
    if (word == "false") return false;
    return std::nullopt;
}

std::optional<double> jsonGetNumber(std::string_view json, std::string_view key) {
    const auto pos = findTopLevelValue(json, key);
    if (!pos) return std::nullopt;
    double v = 0;
    const auto [end, error] = std::from_chars(json.data() + *pos, json.data() + json.size(), v);
    if (error != std::errc{} || !std::isfinite(v)) return std::nullopt;
    return v;
}

int connectUnixSocket(const std::string &socketPath, int timeoutMs) {
    sockaddr_un addr{};
    if (socketPath.empty() || socketPath.size() >= sizeof(addr.sun_path)) return -1;
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (::connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) < 0) {
        // A UNIX socket connects at once or not at all. EAGAIN: the queue of the listener is full, and there is nothing
        // to poll for: the socket says it is writable without being connected.
        const bool mayRetry = errno == EAGAIN || errno == EINTR;
        const int left = msUntil(deadline);
        if (!mayRetry || left == 0) {
            ::close(fd);
            return -1;
        }
        ::poll(nullptr, 0, std::min(left, 10));
    }
    return fd;
}

bool isPeerTrusted(int fd) {
    ucred peer{};
    socklen_t size = sizeof(peer);
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) < 0 || size != sizeof(peer)) return false;
    return peer.uid == 0 || peer.uid == ::geteuid();
}

bool writeJsonLine(int fd, std::string_view line, int timeoutMs) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::string payload;
    payload.reserve(line.size() + 1);
    payload.append(line);
    if (payload.empty() || payload.back() != '\n') payload.push_back('\n');

    size_t sent = 0;
    while (sent < payload.size()) {
        // Never blocks in send(), whatever the descriptor is set to: somebody who reads a byte now and then would hold us up
        const ssize_t n = ::send(fd, payload.data() + sent, payload.size() - sent, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0) {
            sent += size_t(n);
            continue;
        }
        if (n == 0) return false;
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
        const int left = msUntil(deadline);
        if (left == 0) return false;
        pollfd pfd{fd, POLLOUT, 0};
        if (::poll(&pfd, 1, left) < 0 && errno != EINTR) return false;
    }
    return true;
}

std::optional<std::string> readJsonLine(int fd, std::string &buffer, int timeoutMs, size_t maxBytes) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    size_t searched = 0;
    while (true) {
        if (const auto nl = buffer.find('\n', searched); nl != std::string::npos) {
            if (nl > maxBytes) return std::nullopt;
            std::string line = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            return line;
        }
        searched = buffer.size();
        if (buffer.size() >= maxBytes) return std::nullopt;

        const int left = msUntil(deadline);
        if (left == 0) return std::nullopt;
        pollfd pfd{fd, POLLIN, 0};
        const int pr = ::poll(&pfd, 1, left);
        if (pr < 0 && errno != EINTR) return std::nullopt;
        if (pr <= 0) continue;

        char chunk[4096];
        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return std::nullopt;
        }
        if (n == 0) return std::nullopt;
        buffer.append(chunk, size_t(n));
    }
}

bool isValidUsername(std::string_view user) {
    if (user.empty() || user.size() > 64) return false;
    if (user == "." || user == "..") return false;
    // Not isalnum(): the locale of a program that uses PAM may take other bytes for letters
    for (const char c : user) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!(plain || c == '_' || c == '-' || c == '.')) return false;
    }
    return true;
}

} // namespace lumen_id
