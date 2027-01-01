#include "greetd_auth.hpp"

#include "os_services/json.hpp"

#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>

namespace os_lock {
namespace {

constexpr uint32_t kMaxResponseBytes = 1024 * 1024;
constexpr int kMaxProtocolSteps = 16;

// Single anonymous page for serializing secret-bearing JSON frames without heap copies or reallocations.
class WipedPage {
public:
    static constexpr size_t kSize = 4096;

    WipedPage() {
        void *mem = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem != MAP_FAILED) {
            page_ = static_cast<char *>(mem);
            mlock(page_, kSize); // best effort, as in Secret
            madvise(page_, kSize, MADV_DONTDUMP);
            madvise(page_, kSize, MADV_WIPEONFORK);
        }
    }
    ~WipedPage() {
        if (page_) {
            explicit_bzero(page_, kSize);
            munmap(page_, kSize);
        }
    }
    WipedPage(const WipedPage &) = delete;
    WipedPage &operator=(const WipedPage &) = delete;

    char *data() const { return page_; }
    bool valid() const { return page_ != nullptr; }

private:
    char *page_ = nullptr;
};

struct UniqueFd {
    int fd = -1;
    explicit UniqueFd(int descriptor = -1) : fd(descriptor) {}
    ~UniqueFd() {
        if (fd >= 0) close(fd);
    }
    UniqueFd(UniqueFd &&other) noexcept : fd(std::exchange(other.fd, -1)) {}
    UniqueFd &operator=(UniqueFd &&other) noexcept {
        if (this != &other) {
            if (fd >= 0) close(fd);
            fd = std::exchange(other.fd, -1);
        }
        return *this;
    }
    UniqueFd(const UniqueFd &) = delete;
    UniqueFd &operator=(const UniqueFd &) = delete;
    bool valid() const { return fd >= 0; }
};

struct WipeOnExit {
    Secret &secret;
    ~WipeOnExit() { secret.clear(); }
};

bool appendRaw(char *&dst, const char *end, std::string_view text) {
    if (size_t(end - dst) < text.size()) return false;
    std::memcpy(dst, text.data(), text.size());
    dst += text.size();
    return true;
}

bool appendJsonEscaped(char *&dst, const char *end, std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    for (const char ch : text) {
        const auto uc = static_cast<unsigned char>(ch);
        switch (uc) {
        case '"':
            if (!appendRaw(dst, end, "\\\"")) return false;
            break;
        case '\\':
            if (!appendRaw(dst, end, "\\\\")) return false;
            break;
        case '\b':
            if (!appendRaw(dst, end, "\\b")) return false;
            break;
        case '\f':
            if (!appendRaw(dst, end, "\\f")) return false;
            break;
        case '\n':
            if (!appendRaw(dst, end, "\\n")) return false;
            break;
        case '\r':
            if (!appendRaw(dst, end, "\\r")) return false;
            break;
        case '\t':
            if (!appendRaw(dst, end, "\\t")) return false;
            break;
        default:
            if (uc < 0x20) {
                const char esc[6] = {'\\', 'u', '0', '0', kHex[(uc >> 4) & 0x0f], kHex[uc & 0x0f]};
                if (!appendRaw(dst, end, {esc, 6})) return false;
            } else {
                if (dst >= end) return false;
                *dst++ = ch;
            }
            break;
        }
    }
    return true;
}

std::string jsonQuote(std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    for (const char ch : text) {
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
    out.push_back('"');
    return out;
}

std::string jsonStringArray(const std::vector<std::string> &items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += jsonQuote(items[i]);
    }
    out.push_back(']');
    return out;
}

bool setSocketTimeout(int fd, std::chrono::seconds timeout) {
    timeval tv{};
    tv.tv_sec = timeout.count();
    tv.tv_usec = 0;
    return setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0 &&
           setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0;
}

bool sendAll(int fd, const void *buffer, size_t length) {
    const auto *ptr = static_cast<const char *>(buffer);
    size_t sent = 0;
    while (sent < length) {
        const ssize_t n = send(fd, ptr + sent, length - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += size_t(n);
    }
    return true;
}

bool recvAll(int fd, void *buffer, size_t length) {
    auto *ptr = static_cast<char *>(buffer);
    size_t received = 0;
    while (received < length) {
        const ssize_t n = recv(fd, ptr + received, length - received, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        received += size_t(n);
    }
    return true;
}

bool sendFrame(int fd, std::string_view payload) {
    if (payload.size() > kMaxResponseBytes) return false;
    const auto length = static_cast<uint32_t>(payload.size());
    return sendAll(fd, &length, sizeof(length)) && sendAll(fd, payload.data(), payload.size());
}

bool sendPasswordResponse(int fd, const Secret &password) {
    WipedPage page;
    if (!page.valid()) return false;
    char *const start = page.data() + sizeof(uint32_t);
    char *const end = page.data() + WipedPage::kSize;
    char *dst = start;
    if (!appendRaw(dst, end, "{\"type\":\"post_auth_message_response\",\"response\":\"") ||
        !appendJsonEscaped(dst, end, password.view()) || !appendRaw(dst, end, "\"}")) {
        return false;
    }
    const auto jsonLen = static_cast<uint32_t>(dst - start);
    std::memcpy(page.data(), &jsonLen, sizeof(jsonLen));
    return sendAll(fd, page.data(), sizeof(uint32_t) + jsonLen);
}

bool recvFrame(int fd, std::string &out) {
    uint32_t length = 0;
    if (!recvAll(fd, &length, sizeof(length))) return false;
    if (length == 0 || length > kMaxResponseBytes) return false;
    out.assign(length, '\0');
    return recvAll(fd, out.data(), length);
}

void cancelBestEffort(int fd) {
    if (fd < 0) return;
    setSocketTimeout(fd, std::chrono::seconds{1});
    if (sendFrame(fd, "{\"type\":\"cancel_session\"}")) {
        std::string ignored;
        recvFrame(fd, ignored);
    }
}

bool looksLikeAuthFailure(std::string_view description) {
    std::string lower;
    lower.reserve(description.size());
    for (const char ch : description) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    return lower.find("auth") != std::string::npos || lower.find("password") != std::string::npos ||
           lower.find("denied") != std::string::npos;
}

UniqueFd connectSocket(const std::string &path, std::chrono::seconds timeout, std::string &errorOut) {
    if (path.empty()) {
        errorOut = "GREETD_SOCK is not set";
        return UniqueFd{};
    }
    sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) {
        errorOut = "GREETD_SOCK path is too long";
        return UniqueFd{};
    }
    UniqueFd sock(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    if (!sock.valid()) {
        errorOut = std::string("socket: ") + std::strerror(errno);
        return UniqueFd{};
    }
    setSocketTimeout(sock.fd, timeout);
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    while (connect(sock.fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) < 0) {
        if (errno == EINTR) continue;
        errorOut = std::string("connect: ") + std::strerror(errno);
        return UniqueFd{};
    }
    return sock;
}

} // namespace

std::vector<std::string> GreetdAuthBackend::defaultSessionCmd() {
    if (access("/usr/local/bin/os-user-session", X_OK) == 0) {
        return {"/usr/local/bin/os-user-session"};
    }
    if (access("/usr/bin/uwsm", X_OK) == 0) {
        return {"uwsm", "start", "-e", "-D", "Hyprland", "hyprland.desktop"};
    }
    return {"/usr/bin/start-hyprland"};
}

std::vector<std::string> GreetdAuthBackend::defaultSessionEnv() {
    return {
        "XDG_SESSION_TYPE=wayland",
        "XDG_SESSION_DESKTOP=Hyprland",
        "XDG_CURRENT_DESKTOP=Hyprland",
    };
}

GreetdAuthBackend::GreetdAuthBackend() : GreetdAuthBackend(Options{}) {}

GreetdAuthBackend::GreetdAuthBackend(Options options) : options_(std::move(options)) {
    if (options_.socketPath.empty()) {
        if (const char *env = std::getenv("GREETD_SOCK")) options_.socketPath = env;
    }
    if (options_.sessionCmd.empty()) options_.sessionCmd = defaultSessionCmd();
    if (options_.sessionEnv.empty()) options_.sessionEnv = defaultSessionEnv();
}

AuthResult GreetdAuthBackend::authenticate(Secret password) {
    WipeOnExit wipe{password};
    using Outcome = AuthResult::Outcome;

    if (options_.user.empty()) return {Outcome::Unavailable, "no target user"};
    std::string connectError;
    UniqueFd sock = connectSocket(options_.socketPath, options_.timeout, connectError);
    if (!sock.valid()) return {Outcome::Unavailable, std::move(connectError)};

    const std::string createReq = "{\"type\":\"create_session\",\"username\":" + jsonQuote(options_.user) + "}";
    if (!sendFrame(sock.fd, createReq)) {
        return {Outcome::Unavailable, "failed to send create_session"};
    }

    bool passwordSent = false;
    std::string lastError;

    for (int step = 0; step < kMaxProtocolSteps; ++step) {
        std::string raw;
        if (!recvFrame(sock.fd, raw)) {
            cancelBestEffort(sock.fd);
            return {Outcome::Unavailable, "greetd connection closed"};
        }
        const auto json = os_services::Json::parse(raw);
        if (!json || !json->isObject()) {
            cancelBestEffort(sock.fd);
            return {Outcome::Unavailable, "invalid greetd response"};
        }

        const std::string type = (*json)["type"].string();
        if (type == "auth_message") {
            const std::string msgType = (*json)["auth_message_type"].string();
            const std::string msg = (*json)["auth_message"].string();
            if (msgType == "secret" || msgType == "visible") {
                if (passwordSent) {
                    cancelBestEffort(sock.fd);
                    return {Outcome::Denied, lastError};
                }
                const bool sent = sendPasswordResponse(sock.fd, password);
                password.clear();
                passwordSent = true;
                if (!sent) {
                    cancelBestEffort(sock.fd);
                    return {Outcome::Unavailable, "failed to send password response"};
                }
            } else if (msgType == "info" || msgType == "error") {
                if (msgType == "error" && !msg.empty()) {
                    if (!lastError.empty()) lastError += " ";
                    lastError += msg;
                }
                if (!sendFrame(sock.fd, "{\"type\":\"post_auth_message_response\",\"response\":null}")) {
                    cancelBestEffort(sock.fd);
                    return {Outcome::Unavailable, "failed to acknowledge auth_message"};
                }
            } else {
                cancelBestEffort(sock.fd);
                return {Outcome::Unavailable, "unsupported greetd auth_message_type"};
            }
        } else if (type == "success") {
            password.clear();
            const std::string startReq = "{\"type\":\"start_session\",\"cmd\":" +
                jsonStringArray(options_.sessionCmd) + ",\"env\":" + jsonStringArray(options_.sessionEnv) + "}";
            if (!sendFrame(sock.fd, startReq)) {
                cancelBestEffort(sock.fd);
                return {Outcome::Unavailable, "failed to send start_session"};
            }
            std::string startRaw;
            if (!recvFrame(sock.fd, startRaw)) {
                cancelBestEffort(sock.fd);
                return {Outcome::Unavailable, "greetd closed during start_session"};
            }
            const auto startJson = os_services::Json::parse(startRaw);
            if (startJson && startJson->isObject() && (*startJson)["type"].string() == "success") {
                return {Outcome::Success, {}};
            }
            std::string errMsg = "failed to start session";
            if (startJson && startJson->isObject()) {
                const std::string desc = (*startJson)["description"].string();
                if (!desc.empty()) errMsg = desc;
            }
            cancelBestEffort(sock.fd);
            return {Outcome::Unavailable, std::move(errMsg)};
        } else if (type == "error") {
            const std::string errType = (*json)["error_type"].string();
            const std::string desc = (*json)["description"].string();
            cancelBestEffort(sock.fd);
            std::string message = !desc.empty() ? desc : lastError;
            if (errType == "auth_error" || looksLikeAuthFailure(desc)) {
                return {Outcome::Denied, std::move(message)};
            }
            return {Outcome::Unavailable, std::move(message)};
        } else {
            cancelBestEffort(sock.fd);
            return {Outcome::Unavailable, "unexpected greetd response"};
        }
    }

    cancelBestEffort(sock.fd);
    return {Outcome::Unavailable, "too many greetd auth steps"};
}

AuthResult GreetdAuthBackend::authenticateBiometric() {
    using Outcome = AuthResult::Outcome;

    if (options_.user.empty()) return {Outcome::Unavailable, "no target user"};
    std::string connectError;
    UniqueFd sock = connectSocket(options_.socketPath, options_.timeout, connectError);
    if (!sock.valid()) return {Outcome::Unavailable, std::move(connectError)};

    const std::string createReq = "{\"type\":\"create_session\",\"username\":" + jsonQuote(options_.user) + "}";
    if (!sendFrame(sock.fd, createReq)) {
        return {Outcome::Unavailable, "failed to send create_session"};
    }

    std::string lastError;
    for (int step = 0; step < kMaxProtocolSteps; ++step) {
        std::string raw;
        if (!recvFrame(sock.fd, raw)) {
            cancelBestEffort(sock.fd);
            return {Outcome::Unavailable, "greetd connection closed"};
        }
        const auto json = os_services::Json::parse(raw);
        if (!json || !json->isObject()) {
            cancelBestEffort(sock.fd);
            return {Outcome::Unavailable, "invalid greetd response"};
        }

        const std::string type = (*json)["type"].string();
        if (type == "auth_message") {
            const std::string msgType = (*json)["auth_message_type"].string();
            const std::string msg = (*json)["auth_message"].string();
            if (msgType == "info" || msgType == "error") {
                if (msgType == "error" && !msg.empty()) {
                    if (!lastError.empty()) lastError += " ";
                    lastError += msg;
                }
                if (!sendFrame(sock.fd, "{\"type\":\"post_auth_message_response\",\"response\":null}")) {
                    cancelBestEffort(sock.fd);
                    return {Outcome::Unavailable, "failed to acknowledge auth_message"};
                }
            } else {
                // PAM fell through to a password prompt (approval expired or pam_lumen_id not approved).
                cancelBestEffort(sock.fd);
                return {Outcome::Denied, lastError};
            }
        } else if (type == "success") {
            const std::string startReq = "{\"type\":\"start_session\",\"cmd\":" +
                jsonStringArray(options_.sessionCmd) + ",\"env\":" + jsonStringArray(options_.sessionEnv) + "}";
            if (!sendFrame(sock.fd, startReq)) {
                cancelBestEffort(sock.fd);
                return {Outcome::Unavailable, "failed to send start_session"};
            }
            std::string startRaw;
            if (!recvFrame(sock.fd, startRaw)) {
                cancelBestEffort(sock.fd);
                return {Outcome::Unavailable, "greetd closed during start_session"};
            }
            const auto startJson = os_services::Json::parse(startRaw);
            if (startJson && startJson->isObject() && (*startJson)["type"].string() == "success") {
                return {Outcome::Success, {}};
            }
            std::string errMsg = "failed to start session";
            if (startJson && startJson->isObject()) {
                const std::string desc = (*startJson)["description"].string();
                if (!desc.empty()) errMsg = desc;
            }
            cancelBestEffort(sock.fd);
            return {Outcome::Unavailable, std::move(errMsg)};
        } else if (type == "error") {
            const std::string errType = (*json)["error_type"].string();
            const std::string desc = (*json)["description"].string();
            cancelBestEffort(sock.fd);
            std::string message = !desc.empty() ? desc : lastError;
            if (errType == "auth_error" || looksLikeAuthFailure(desc)) {
                return {Outcome::Denied, std::move(message)};
            }
            return {Outcome::Unavailable, std::move(message)};
        } else {
            cancelBestEffort(sock.fd);
            return {Outcome::Unavailable, "unexpected greetd response"};
        }
    }

    cancelBestEffort(sock.fd);
    return {Outcome::Unavailable, "too many greetd auth steps"};
}

} // namespace os_lock
