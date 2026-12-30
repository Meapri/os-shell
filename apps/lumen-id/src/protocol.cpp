#include "protocol.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdlib>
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

// Locates the value start position for a top-level key in a JSON object.
std::optional<size_t> findTopLevelValue(std::string_view json, std::string_view key) {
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
            default: out.push_back(c); break;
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
    if (tail.rfind("true", 0) == 0) return true;
    if (tail.rfind("false", 0) == 0) return false;
    return std::nullopt;
}

std::optional<double> jsonGetNumber(std::string_view json, std::string_view key) {
    const auto pos = findTopLevelValue(json, key);
    if (!pos) return std::nullopt;
    const std::string sub(json.substr(*pos, std::min<size_t>(64, json.size() - *pos)));
    char *end = nullptr;
    const double v = std::strtod(sub.c_str(), &end);
    if (!end || end == sub.c_str()) return std::nullopt;
    return v;
}

int connectUnixSocket(const std::string &socketPath, int timeoutMs) {
    if (socketPath.empty()) return -1;
    sockaddr_un addr{};
    if (socketPath.size() >= sizeof(addr.sun_path)) return -1;

    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);

    int rc = ::connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS && errno != EAGAIN) {
        ::close(fd);
        return -1;
    }
    if (rc < 0) {
        pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        int pr = ::poll(&pfd, 1, timeoutMs);
        if (pr <= 0) {
            ::close(fd);
            return -1;
        }
        int err = 0;
        socklen_t len = sizeof(err);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0) {
            ::close(fd);
            return -1;
        }
    }
    return fd;
}

bool writeJsonLine(int fd, std::string_view line) {
    std::string payload;
    payload.reserve(line.size() + 1);
    payload.append(line);
    if (payload.empty() || payload.back() != '\n') payload.push_back('\n');

    size_t sent = 0;
    while (sent < payload.size()) {
        const ssize_t n = ::send(fd, payload.data() + sent, payload.size() - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                pollfd pfd{fd, POLLOUT, 0};
                if (::poll(&pfd, 1, 1000) <= 0) return false;
                continue;
            }
            return false;
        }
        if (n == 0) return false;
        sent += size_t(n);
    }
    return true;
}

std::optional<std::string> readJsonLine(int fd, std::string &buffer, int timeoutMs, size_t maxBytes) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (true) {
        if (const auto nl = buffer.find('\n'); nl != std::string::npos) {
            std::string line = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            return line;
        }
        if (buffer.size() >= maxBytes) return std::nullopt;

        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) return std::nullopt;
        const int rem = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());

        pollfd pfd{fd, POLLIN, 0};
        const int pr = ::poll(&pfd, 1, std::max(1, rem));
        if (pr < 0) {
            if (errno == EINTR) continue;
            return std::nullopt;
        }
        if (pr == 0) return std::nullopt;

        char chunk[4096];
        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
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
    for (char c : user) {
        const auto uc = static_cast<unsigned char>(c);
        if (!(std::isalnum(uc) || c == '_' || c == '-' || c == '.')) return false;
    }
    return true;
}

} // namespace lumen_id
