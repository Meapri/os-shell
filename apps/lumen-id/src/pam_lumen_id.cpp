// pam_lumen_id.so: Minimal, fail-safe PAM authentication module for Lumen ID.
// Queries lumen-idd over /run/lumen-id/lumen-id.sock to atomically consume a short-lived (<=15s),
// single-use IR facial recognition approval issued for the authenticating user.
// On ANY error, missing daemon, timeout, or unapproved login, returns PAM_IGNORE so password auth always works.
#include "protocol.hpp"

#define PAM_SM_AUTH
#include <security/pam_ext.h>
#include <security/pam_modules.h>
#include <unistd.h>

#include <exception>
#include <string>
#include <string_view>

namespace {

std::string parseSocketArg(int argc, const char **argv) {
    for (int i = 0; i < argc; ++i) {
        if (!argv[i]) continue;
        std::string_view arg(argv[i]);
        constexpr std::string_view kPrefix = "socket=";
        if (arg.rfind(kPrefix, 0) == 0) {
            return std::string(arg.substr(kPrefix.size()));
        }
    }
    return lumen_id::kDefaultSocketPath;
}

// Together these are the longest that a login can wait for this module.
constexpr int kConnectMs = 400, kSendMs = 200, kAnswerMs = 500;

// True only when a daemon of root's says so in as many words.
bool consumeApproval(const std::string &socketPath, const std::string &user) {
    struct Connection {
        int fd;
        ~Connection() {
            if (fd >= 0) ::close(fd);
        }
    } const connection{lumen_id::connectUnixSocket(socketPath, kConnectMs)};
    if (connection.fd < 0 || !lumen_id::isPeerTrusted(connection.fd)) return false;
    const std::string request = "{\"cmd\":\"consume_approval\",\"user\":" + lumen_id::jsonQuote(user) + "}";
    if (!lumen_id::writeJsonLine(connection.fd, request, kSendMs)) return false;
    std::string buffer;
    const auto answer = lumen_id::readJsonLine(connection.fd, buffer, kAnswerMs, 4096);
    return answer && answer->ends_with('}') && lumen_id::jsonGetBool(*answer, "ok").value_or(false);
}

} // namespace

extern "C" {

__attribute__((visibility("default")))
int pam_sm_authenticate(pam_handle_t *pamh, int /*flags*/, int argc, const char **argv) {
    // An exception must not get into the C code of the program that wants to log somebody in.
    try {
        const char *rawUser = nullptr;
        if (pam_get_user(pamh, &rawUser, nullptr) != PAM_SUCCESS || !rawUser) return PAM_IGNORE;
        const std::string user(rawUser);
        if (!lumen_id::isValidUsername(user)) return PAM_IGNORE;
        return consumeApproval(parseSocketArg(argc, argv), user) ? PAM_SUCCESS : PAM_IGNORE;
    } catch (const std::exception &) {
        return PAM_IGNORE;
    }
}

__attribute__((visibility("default")))
int pam_sm_setcred(pam_handle_t * /*pamh*/, int /*flags*/, int /*argc*/, const char ** /*argv*/) {
    return PAM_SUCCESS;
}

} // extern "C"
