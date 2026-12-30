// Authenticates a user and starts their session through greetd's UNIX socket IPC protocol.
#pragma once

#include "pam_auth.hpp"

#include <chrono>
#include <string>
#include <vector>

namespace os_lock {

class GreetdAuthBackend final : public AuthBackend {
public:
    struct Options {
        std::string socketPath;              // default: GREETD_SOCK environment variable
        std::string user;                    // target login username (e.g., "naen")
        std::vector<std::string> sessionCmd; // default: uwsm if /usr/bin/uwsm exists, else /usr/bin/start-hyprland
        std::vector<std::string> sessionEnv; // default: Wayland + Hyprland desktop env vars
        std::chrono::seconds timeout{15};    // socket send/recv timeout
    };

    static std::vector<std::string> defaultSessionCmd();
    static std::vector<std::string> defaultSessionEnv();

    GreetdAuthBackend();
    explicit GreetdAuthBackend(Options options);

    AuthResult authenticate(Secret password) override;
    AuthResult authenticateBiometric() override;

    const std::string &socketPath() const { return options_.socketPath; }
    const std::string &user() const { return options_.user; }
    const std::vector<std::string> &sessionCmd() const { return options_.sessionCmd; }
    const std::vector<std::string> &sessionEnv() const { return options_.sessionEnv; }

private:
    Options options_;
};

} // namespace os_lock
