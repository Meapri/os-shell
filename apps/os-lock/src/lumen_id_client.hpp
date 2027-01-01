// Non-blocking Lumen ID biometric client on the Wayland EventLoop, with a multi-monitor fan-out hub
// and a mock backend for preview and automated tests.
#pragma once

#include "UiUiLinux/EventLoop.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace os_lock {

enum class LumenIdPhase {
    Hidden,        // disabled, not enrolled, or daemon unavailable
    Scanning,      // IR camera active, looking for a face
    FaceDetected,  // face seen, matching against enrolled embeddings
    Matched,       // verified by lumen-idd
    NotRecognized, // saw face, did not match -> clickable Retry
    Timeout,       // timed out without match -> clickable Retry
};

const char *lumenIdPhaseName(LumenIdPhase phase);

class BiometricClient {
public:
    using Observer = std::function<void(LumenIdPhase phase, const std::string &detail)>;

    virtual ~BiometricClient() = default;
    // Starts scanning (or subscribes to an active scan in a shared hub).
    virtual int subscribe(Observer observer) = 0;
    virtual void unsubscribe(int id) = 0;
    // Starts or restarts a scan immediately.
    virtual void startScan() = 0;
    // Stops any in-flight scan and clears pending daemon approval.
    virtual void cancel() = 0;
    virtual LumenIdPhase phase() const = 0;
    // Whether a scan will probably show something, known before there is one
    virtual bool isLikely() const = 0;
    // true: unlock immediately on Matched; false: show verified checkmark and wait for key/click to dismiss.
    virtual bool autoDismiss() const { return true; }

    // After as many wrong passwords as pam_faillock allows by default, only the password opens the lock. All screens
    // share the client, so it does not matter on which of them they were typed.
    static constexpr int kPasswordFailureLimit = 3;
    void passwordFailed() {
        if (++passwordFailures_ >= kPasswordFailureLimit) startScan(); // which only hides it now
    }
    bool isBlocked() const { return passwordFailures_ >= kPasswordFailureLimit; }

private:
    int passwordFailures_ = 0;
};

// Connects asynchronously over /run/lumen-id/lumen-id.sock on the EventLoop (no extra threads, zero idle wakeups).
class LumenIdSocketClient final : public BiometricClient {
public:
    struct Options {
        std::string socketPath = "/run/lumen-id/lumen-id.sock";
        std::string user;
        bool issueApproval = false; // true in --greeter mode so pam_lumen_id.so can authorize greetd
        // Longer than any scan. A daemon that hangs must not leave the lock screen scanning for ever, without a retry.
        std::chrono::milliseconds longestSilence{45000};
    };

    LumenIdSocketClient(uiui::wayland::EventLoop &loop, Options options);
    ~LumenIdSocketClient() override;
    LumenIdSocketClient(const LumenIdSocketClient &) = delete;
    LumenIdSocketClient &operator=(const LumenIdSocketClient &) = delete;

    int subscribe(Observer observer) override;
    void unsubscribe(int id) override;
    void startScan() override;
    void cancel() override;
    LumenIdPhase phase() const override { return phase_; }
    bool isLikely() const override;
    bool autoDismiss() const override { return autoDismiss_; }

private:
    int connectToDaemon() const; // -1 without one
    void dropApproval();
    void onReadable(uint32_t events);
    void handleLine(std::string_view line);
    void closeSocket();
    void setPhase(LumenIdPhase next, const std::string &detail = {});

    uiui::wayland::EventLoop &loop_;
    Options options_;
    int fd_ = -1;
    std::unique_ptr<uiui::wayland::EventLoop::Watch> watch_;
    std::string rxBuffer_;
    LumenIdPhase phase_ = LumenIdPhase::Hidden;
    bool autoDismiss_ = true;
    bool approved_ = false; // the daemon may still hold an approval for PAM
    uint64_t scan_ = 0;     // an observer may start another one
    uiui::wayland::Timer silence_;
    std::string detail_;
    int nextId_ = 1;
    std::vector<std::pair<int, Observer>> observers_;
};

// Deterministic timer-driven mock for os-lock-preview and headless E2E tests.
class MockBiometricClient final : public BiometricClient {
public:
    enum class Mode {
        Matched,
        MatchedWait, // matches with autoDismiss=false (waits for key/click to dismiss)
        MatchedHold, // stays in Matched visually for screenshot inspection
        FaceDetectedHold,
        NotRecognized,
        Timeout,
        Scanning,
        Unavailable,
    };
    struct Options {
        Mode mode = Mode::Matched;
        std::chrono::milliseconds detectDelay{250};
        std::chrono::milliseconds finishDelay{600};
    };

    static std::optional<Mode> parseMode(std::string_view text);

    MockBiometricClient(uiui::wayland::EventLoop &loop, Options options);
    ~MockBiometricClient() override;

    int subscribe(Observer observer) override;
    void unsubscribe(int id) override;
    void startScan() override;
    void cancel() override;
    LumenIdPhase phase() const override { return phase_; }
    bool isLikely() const override { return !isBlocked() && options_.mode != Mode::Unavailable; }
    bool autoDismiss() const override { return options_.mode != Mode::MatchedWait; }

private:
    void setPhase(LumenIdPhase next, const std::string &detail = {});

    Options options_;
    uiui::wayland::Timer detectTimer_, finishTimer_;
    LumenIdPhase phase_ = LumenIdPhase::Hidden;
    std::string detail_;
    int nextId_ = 1;
    std::vector<std::pair<int, Observer>> observers_;
};

} // namespace os_lock
