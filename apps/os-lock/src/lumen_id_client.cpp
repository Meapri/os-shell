#include "lumen_id_client.hpp"

#include "os_services/json.hpp"

#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <utility>

namespace os_lock {
namespace {

std::string jsonQuote(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

bool sendNonBlocking(int fd, std::string_view payload) {
    size_t sent = 0;
    while (sent < payload.size()) {
        const ssize_t n = ::send(fd, payload.data() + sent, payload.size() - sent, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += size_t(n);
    }
    return true;
}

} // namespace

const char *lumenIdPhaseName(LumenIdPhase phase) {
    switch (phase) {
    case LumenIdPhase::Hidden: return "hidden";
    case LumenIdPhase::Scanning: return "scanning";
    case LumenIdPhase::FaceDetected: return "face_detected";
    case LumenIdPhase::Matched: return "matched";
    case LumenIdPhase::NotRecognized: return "not_recognized";
    case LumenIdPhase::Timeout: return "timeout";
    }
    return "hidden";
}

// ---- LumenIdSocketClient ----

LumenIdSocketClient::LumenIdSocketClient(uiui::wayland::EventLoop &loop, Options options)
    : loop_(loop), options_(std::move(options)) {}

LumenIdSocketClient::~LumenIdSocketClient() {
    cancel();
}

int LumenIdSocketClient::subscribe(Observer observer) {
    const int id = nextId_++;
    observers_.emplace_back(id, std::move(observer));
    return id;
}

void LumenIdSocketClient::unsubscribe(int id) {
    observers_.erase(
        std::remove_if(observers_.begin(), observers_.end(), [id](const auto &p) { return p.first == id; }),
        observers_.end()
    );
}

void LumenIdSocketClient::closeSocket() {
    watch_.reset();
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    rxBuffer_.clear();
}

void LumenIdSocketClient::setPhase(LumenIdPhase next, const std::string &detail) {
    if (phase_ == next && detail_ == detail) return;
    phase_ = next;
    detail_ = detail;
    const auto snapshot = observers_;
    for (const auto &[id, fn] : snapshot) {
        if (fn) fn(phase_, detail_);
    }
}

bool LumenIdSocketClient::isLikely() const {
    return !isBlocked() && !options_.user.empty() && ::access(options_.socketPath.c_str(), W_OK) == 0;
}

void LumenIdSocketClient::startScan() {
    closeSocket();
    if (isBlocked() || options_.user.empty() || options_.socketPath.empty()) {
        setPhase(LumenIdPhase::Hidden);
        return;
    }

    sockaddr_un addr{};
    if (options_.socketPath.size() >= sizeof(addr.sun_path)) {
        setPhase(LumenIdPhase::Hidden);
        return;
    }

    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        setPhase(LumenIdPhase::Hidden);
        return;
    }

    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, options_.socketPath.c_str(), options_.socketPath.size() + 1);

    const int rc = ::connect(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS && errno != EAGAIN) {
        ::close(fd);
        setPhase(LumenIdPhase::Hidden);
        return;
    }

    const std::string req =
        "{\"cmd\":\"verify\",\"user\":" + jsonQuote(options_.user) +
        ",\"issueApproval\":" + (options_.issueApproval ? "true" : "false") + "}\n";

    if (rc == 0 && !sendNonBlocking(fd, req)) {
        ::close(fd);
        setPhase(LumenIdPhase::Hidden);
        return;
    }

    fd_ = fd;
    const bool needsSend = (rc < 0);
    uint32_t events = uint32_t(EPOLLIN | EPOLLHUP | EPOLLERR) | (needsSend ? uint32_t(EPOLLOUT) : 0u);
    auto pendingReq = std::make_shared<std::string>(needsSend ? req : std::string{});

    watch_ = loop_.watch(fd_, events, [this, pendingReq](uint32_t ev) {
        if ((ev & EPOLLOUT) && !pendingReq->empty()) {
            int err = 0;
            socklen_t len = sizeof(err);
            if (::getsockopt(fd_, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err != 0 || !sendNonBlocking(fd_, *pendingReq)) {
                closeSocket();
                setPhase(LumenIdPhase::Hidden);
                return;
            }
            pendingReq->clear();
            // Switch to read-only interest once request is sent
            watch_ = loop_.watch(fd_, EPOLLIN | EPOLLHUP | EPOLLERR, [this](uint32_t rev) { onReadable(rev); });
        }
        if (ev & (EPOLLIN | EPOLLHUP | EPOLLERR)) {
            onReadable(ev);
        }
    });
}

void LumenIdSocketClient::onReadable(uint32_t events) {
    if (fd_ < 0) return;

    char chunk[2048];
    bool closed = false;
    while (true) {
        const ssize_t n = ::recv(fd_, chunk, sizeof(chunk), MSG_DONTWAIT);
        if (n > 0) {
            rxBuffer_.append(chunk, size_t(n));
            if (rxBuffer_.size() > 32768) {
                closed = true;
                break;
            }
        } else if (n == 0) {
            closed = true;
            break;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            closed = true;
            break;
        }
    }

    while (fd_ >= 0) {
        const auto nl = rxBuffer_.find('\n');
        if (nl == std::string::npos) break;
        std::string line = rxBuffer_.substr(0, nl);
        rxBuffer_.erase(0, nl + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) handleLine(line);
    }

    if ((closed || (events & (EPOLLHUP | EPOLLERR))) && fd_ >= 0) {
        closeSocket();
        if (phase_ == LumenIdPhase::Scanning || phase_ == LumenIdPhase::FaceDetected) {
            setPhase(LumenIdPhase::Timeout);
        }
    }
}

void LumenIdSocketClient::handleLine(std::string_view line) {
    const auto parsed = os_services::Json::parse(line);
    if (!parsed || !parsed->isObject()) return;
    const std::string event = (*parsed)["event"].string();

    if (event == "scanning") {
        setPhase(LumenIdPhase::Scanning);
    } else if (event == "face_detected") {
        setPhase(LumenIdPhase::FaceDetected);
    } else if (event == "matched") {
        autoDismiss_ = (*parsed)["autoDismiss"].isBool() ? (*parsed)["autoDismiss"].boolean() : true;
        closeSocket();
        setPhase(LumenIdPhase::Matched);
    } else if (event == "not_recognized") {
        closeSocket();
        setPhase(LumenIdPhase::NotRecognized);
    } else if (event == "timeout") {
        closeSocket();
        setPhase(LumenIdPhase::Timeout);
    } else if (event == "unavailable") {
        const std::string reason = (*parsed)["reason"].string();
        closeSocket();
        setPhase(LumenIdPhase::Hidden, reason);
    } else if (event == "cancelled") {
        closeSocket();
        if (phase_ == LumenIdPhase::Scanning || phase_ == LumenIdPhase::FaceDetected) {
            setPhase(LumenIdPhase::Timeout);
        }
    }
}

void LumenIdSocketClient::cancel() {
    if (fd_ >= 0) {
        const std::string req = "{\"cmd\":\"cancel\",\"user\":" + jsonQuote(options_.user) + "}\n";
        sendNonBlocking(fd_, req);
    }
    closeSocket();
    if (phase_ == LumenIdPhase::Scanning || phase_ == LumenIdPhase::FaceDetected) {
        setPhase(LumenIdPhase::Timeout);
    }
}

// ---- MockBiometricClient ----

std::optional<MockBiometricClient::Mode> MockBiometricClient::parseMode(std::string_view text) {
    if (text == "matched") return Mode::Matched;
    if (text == "matched-wait") return Mode::MatchedWait;
    if (text == "matched-hold") return Mode::MatchedHold;
    if (text == "face-detected") return Mode::FaceDetectedHold;
    if (text == "not-recognized" || text == "failed") return Mode::NotRecognized;
    if (text == "timeout") return Mode::Timeout;
    if (text == "scanning") return Mode::Scanning;
    if (text == "unavailable" || text == "off") return Mode::Unavailable;
    return std::nullopt;
}

MockBiometricClient::MockBiometricClient(uiui::wayland::EventLoop &loop, Options options)
    : options_(options),
      detectTimer_(loop, [this] {
          if (phase_ == LumenIdPhase::Scanning) setPhase(LumenIdPhase::FaceDetected);
      }),
      finishTimer_(loop, [this] {
          if (phase_ != LumenIdPhase::Scanning && phase_ != LumenIdPhase::FaceDetected) return;
          switch (options_.mode) {
          case Mode::Matched:
          case Mode::MatchedWait:
          case Mode::MatchedHold: setPhase(LumenIdPhase::Matched); break;
          case Mode::FaceDetectedHold: setPhase(LumenIdPhase::FaceDetected); break;
          case Mode::NotRecognized: setPhase(LumenIdPhase::NotRecognized); break;
          case Mode::Timeout: setPhase(LumenIdPhase::Timeout); break;
          case Mode::Scanning: break;
          case Mode::Unavailable: setPhase(LumenIdPhase::Hidden); break;
          }
      }) {}

MockBiometricClient::~MockBiometricClient() {
    cancel();
}

int MockBiometricClient::subscribe(Observer observer) {
    const int id = nextId_++;
    observers_.emplace_back(id, std::move(observer));
    return id;
}

void MockBiometricClient::unsubscribe(int id) {
    observers_.erase(
        std::remove_if(observers_.begin(), observers_.end(), [id](const auto &p) { return p.first == id; }),
        observers_.end()
    );
}

void MockBiometricClient::setPhase(LumenIdPhase next, const std::string &detail) {
    if (phase_ == next && detail_ == detail) return;
    phase_ = next;
    detail_ = detail;
    const auto snapshot = observers_;
    for (const auto &[id, fn] : snapshot) {
        if (fn) fn(phase_, detail_);
    }
}

void MockBiometricClient::startScan() {
    detectTimer_.stop();
    finishTimer_.stop();
    if (isBlocked() || options_.mode == Mode::Unavailable) {
        setPhase(LumenIdPhase::Hidden);
        return;
    }
    setPhase(LumenIdPhase::Scanning);
    if (options_.mode == Mode::Scanning) return;
    if (options_.mode == Mode::Matched || options_.mode == Mode::MatchedWait || options_.mode == Mode::NotRecognized) {
        detectTimer_.start(options_.detectDelay);
    }
    if (options_.mode == Mode::MatchedHold || options_.mode == Mode::FaceDetectedHold) {
        finishTimer_.start(std::chrono::milliseconds{50});
        return;
    }
    finishTimer_.start(options_.finishDelay);
}

void MockBiometricClient::cancel() {
    detectTimer_.stop();
    finishTimer_.stop();
    if (phase_ == LumenIdPhase::Scanning || phase_ == LumenIdPhase::FaceDetected) {
        setPhase(LumenIdPhase::Timeout);
    }
}

} // namespace os_lock
