// Checks a password without holding up the event loop.
//
//   PamAuthenticator auth(loop, std::make_unique<PamAuthBackend>());
//   auth.authenticate(std::move(secret), [](const AuthResult &result) { ... });   // back on the loop
//
// The worker thread starts with the first request and then sleeps on a condition variable; an eventfd on the
// loop reports its answer. Neither wakes up between requests. Passwords are never logged, nor is their length.
#pragma once

#include "UiUiLinux/EventLoop.h"
#include "secret.hpp"

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

namespace os_lock {

struct AuthResult {
    enum class Outcome {
        Success,
        Denied,      // wrong password, or an account that may not be used
        Unavailable, // it could not be checked
    };
    Outcome outcome = Outcome::Unavailable;
    std::string message; // what PAM had to say, such as how long pam_faillock keeps the account locked

    bool ok() const { return outcome == Outcome::Success; }
};

class AuthBackend {
public:
    virtual ~AuthBackend() = default;
    // Called on the worker thread, and may block. Wipes the password as soon as it is done with it.
    virtual AuthResult authenticate(Secret password) = 0;
    // Called on the worker thread after Lumen ID biometric verification succeeded.
    virtual AuthResult authenticateBiometric() {
        return {AuthResult::Outcome::Unavailable, "biometric authentication is not supported"};
    }
};

class PamAuthBackend final : public AuthBackend {
public:
    struct Options {
        std::string service = "hyprlock";
        std::string fallbackService = "login"; // when there is no configuration for `service`
        // Asked before a face opens the lock: its auth rules say whether it may, such as pam_faillock's preauth. They
        // must not need a password. Without this file only the account rules count.
        std::string faceService = "os-lock-face";
        std::string user;                      // default: the user this process runs as
        std::string configDirectory = {};      // for tests; default: the system's
    };

    PamAuthBackend();
    explicit PamAuthBackend(Options options);
    AuthResult authenticate(Secret password) override;
    AuthResult authenticateBiometric() override;

    // The one of the two services that is configured
    const std::string &service() const { return service_; }
    // The service whose account rules are checked: `service()`, or the fallback if it has none. Asking PAM
    // for rules a service does not have applies those of "other", which deny everyone.
    const std::string &accountService() const { return accountService_; }

private:
    Options options_;
    std::string service_, accountService_;
    bool hasFaceService_ = false;
};

// Accepts one fixed password. For tests and the preview.
class MockAuthBackend final : public AuthBackend {
public:
    struct Options {
        std::string password = "lumen";
        std::chrono::milliseconds delay{0};
        int failures = 0; // deny this many attempts first, whatever the password
        std::string deniedMessage = {};
    };

    explicit MockAuthBackend(Options options) : options_(std::move(options)) {}
    AuthResult authenticate(Secret password) override;
    AuthResult authenticateBiometric() override;
    int attempts() const { return attempts_; }

private:
    Options options_;
    std::atomic<int> attempts_ = 0;
};

class PamAuthenticator {
public:
    using Completion = std::function<void(const AuthResult &)>;

    PamAuthenticator(uiui::wayland::EventLoop &loop, std::unique_ptr<AuthBackend> backend);
    // Does not wait for PAM, which can take seconds to say no; its answer is then dropped.
    ~PamAuthenticator();
    PamAuthenticator(const PamAuthenticator &) = delete;
    PamAuthenticator &operator=(const PamAuthenticator &) = delete;

    // `done` runs on the loop's thread, and may destroy the authenticator. False, with the password wiped,
    // while another check is running.
    bool authenticate(Secret password, Completion done);
    bool authenticateBiometric(Completion done);
    bool isBusy() const { return busy_; }

private:
    struct Shared;
    static void work(const std::shared_ptr<Shared> &shared);
    bool ask(std::optional<Secret> password, Completion done); // or about the face
    void finish();

    std::shared_ptr<Shared> shared_;
    std::unique_ptr<uiui::wayland::EventLoop::Watch> watch_;
    std::thread worker_;
    Completion done_;
    bool busy_ = false;
};

} // namespace os_lock
