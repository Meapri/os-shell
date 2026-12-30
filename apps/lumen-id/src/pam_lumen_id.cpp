// pam_lumen_id.so: Minimal, fail-safe PAM authentication module for Lumen ID.
// Queries lumen-idd over /run/lumen-id/lumen-id.sock to atomically consume a short-lived (<=6s),
// single-use IR facial recognition approval issued for the authenticating user.
// On ANY error, missing daemon, timeout, or unapproved login, returns PAM_IGNORE so password auth always works.
#include "protocol.hpp"

#define PAM_SM_AUTH
#include <security/pam_ext.h>
#include <security/pam_modules.h>
#include <unistd.h>

#include <cstring>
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

} // namespace

extern "C" {

__attribute__((visibility("default")))
int pam_sm_authenticate(pam_handle_t *pamh, int /*flags*/, int argc, const char **argv) {
    const char *rawUser = nullptr;
    if (pam_get_user(pamh, &rawUser, nullptr) != PAM_SUCCESS || !rawUser || !*rawUser) {
        return PAM_IGNORE;
    }
    const std::string user(rawUser);
    if (!lumen_id::isValidUsername(user)) return PAM_IGNORE;

    const std::string socketPath = parseSocketArg(argc, argv);
    const int fd = lumen_id::connectUnixSocket(socketPath, 400);
    if (fd < 0) return PAM_IGNORE;

    const bool sent = lumen_id::writeJsonLine(
        fd, "{\"cmd\":\"consume_approval\",\"user\":" + lumen_id::jsonQuote(user) + "}"
    );
    if (!sent) {
        ::close(fd);
        return PAM_IGNORE;
    }

    std::string buf;
    const auto line = lumen_id::readJsonLine(fd, buf, 500);
    ::close(fd);
    if (!line) return PAM_IGNORE;

    if (lumen_id::jsonGetBool(*line, "ok").value_or(false)) {
        return PAM_SUCCESS;
    }
    return PAM_IGNORE;
}

__attribute__((visibility("default")))
int pam_sm_setcred(pam_handle_t * /*pamh*/, int /*flags*/, int /*argc*/, const char ** /*argv*/) {
    return PAM_SUCCESS;
}

} // extern "C"
