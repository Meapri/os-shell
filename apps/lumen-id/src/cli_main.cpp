// lumen-id: CLI management & enrollment tool for Lumen ID (IR facial recognition).
#include "protocol.hpp"

#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace lumen_id;

constexpr const char *kUsage =
    "usage: lumen-id <command> [options]\n"
    "commands:\n"
    "  status   [--user NAME] [--json]            show Lumen ID camera, model & enrollment status\n"
    "  enroll   [--user NAME] [--label TEXT] [--json]  enroll a face via IR camera (requires root)\n"
    "  test     [--user NAME] [--json]            run a live IR recognition test\n"
    "  delete   [--user NAME] [--id ID | --all] [--json]  remove enrolled face(s) (requires root)\n"
    "  enable   [--json]                          enable Lumen ID (requires root)\n"
    "  disable  [--json]                          disable Lumen ID (requires root)\n"
    "  auto-dismiss <on|off> [--json]             dismiss lock screen immediately or wait for key (requires root)\n"
    "global options:\n"
    "  --socket PATH                              daemon socket path (default /run/lumen-id/lumen-id.sock)\n";

std::string defaultTargetUser() {
    if (const char *sudoUser = std::getenv("SUDO_USER"); sudoUser && *sudoUser && std::string_view(sudoUser) != "root") {
        return sudoUser;
    }
    if (const char *pkexecUid = std::getenv("PKEXEC_UID"); pkexecUid && *pkexecUid) {
        const uid_t uid = static_cast<uid_t>(std::strtoul(pkexecUid, nullptr, 10));
        if (const passwd *pw = getpwuid(uid); pw && pw->pw_name) return pw->pw_name;
    }
    if (const passwd *pw = getpwuid(getuid()); pw && pw->pw_name) return pw->pw_name;
    return {};
}

volatile sig_atomic_t gInterrupted = 0;

void handleInterrupt(int) {
    gInterrupted = 1;
}

// Passes on what the daemon streams until `onLine` returns an exit code. Ctrl+C, SIGTERM and a reader that closed our
// stdout all cancel the scan at once, which turns off the camera and its IR light. The last one matters under pkexec:
// the settings app may not signal a root process, but it can always hang up.
int followEvents(int fd, const std::string &user, bool jsonOut, int silenceMs,
                 const std::function<std::optional<int>(const std::string &)> &onLine) {
    struct sigaction action{};
    action.sa_handler = handleInterrupt; // without SA_RESTART: poll() has to return
    ::sigaction(SIGINT, &action, nullptr);
    ::sigaction(SIGTERM, &action, nullptr);
    ::sigaction(SIGHUP, &action, nullptr);
    ::signal(SIGPIPE, SIG_IGN);

    const auto cancel = [&](int code) {
        writeJsonLine(fd, "{\"cmd\":\"cancel\",\"user\":" + jsonQuote(user) + "}");
        ::close(fd);
        return code;
    };

    constexpr size_t kLongestLine = 1024 * 1024; // a picture is far smaller
    std::string buffer;
    auto lastHeard = std::chrono::steady_clock::now();
    while (true) {
        if (buffer.size() > kLongestLine && buffer.find('\n') == std::string::npos) return cancel(1);
        for (size_t end; (end = buffer.find('\n')) != std::string::npos;) {
            const std::string line = buffer.substr(0, end);
            buffer.erase(0, end + 1);
            if (line.empty()) continue;
            if (jsonOut && (std::printf("%s\n", line.c_str()) < 0 || std::fflush(stdout) != 0)) return cancel(1);
            if (const auto code = onLine(line)) {
                ::close(fd);
                return *code;
            }
        }
        if (gInterrupted) {
            if (jsonOut) {
                std::printf("{\"event\":\"cancelled\"}\n");
                std::fflush(stdout);
            }
            return cancel(130);
        }
        if (std::chrono::steady_clock::now() - lastHeard > std::chrono::milliseconds(silenceMs)) return cancel(1);

        pollfd fds[2] = {{fd, POLLIN, 0}, {STDOUT_FILENO, 0, 0}};
        const int ready = ::poll(fds, 2, 200); // a signal may also arrive just before this
        if (ready < 0 && errno != EINTR) return cancel(1);
        if (ready <= 0) continue;
        if (fds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) return cancel(1);
        if (fds[0].revents == 0) continue;
        char chunk[16384];
        const ssize_t size = ::recv(fd, chunk, sizeof(chunk), MSG_DONTWAIT);
        if (size < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (size <= 0) {
            ::close(fd);
            return 1;
        }
        buffer.append(chunk, size_t(size));
        lastHeard = std::chrono::steady_clock::now();
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        std::fputs(kUsage, stderr);
        return 2;
    }

    std::string cmd = argv[1];
    if (cmd == "-h" || cmd == "--help") {
        std::fputs(kUsage, stdout);
        return 0;
    }

    std::string socketPath = kDefaultSocketPath;
    std::string user = defaultTargetUser();
    std::string label = "기본 얼굴";
    std::string profileId;
    std::string autoDismissArg;
    bool deleteAll = false;
    bool jsonOut = false;

    for (int i = 2; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--json") jsonOut = true;
        else if (arg == "--all") deleteAll = true;
        else if (arg == "--user" && i + 1 < argc) user = argv[++i];
        else if (arg == "--label" && i + 1 < argc) label = argv[++i];
        else if (arg == "--id" && i + 1 < argc) profileId = argv[++i];
        else if (arg == "--socket" && i + 1 < argc) socketPath = argv[++i];
        else if (cmd == "auto-dismiss" && (arg == "on" || arg == "off") && autoDismissArg.empty()) autoDismissArg = std::string(arg);
        else {
            std::fprintf(stderr, "lumen-id: unknown option '%s'\n", argv[i]);
            return 2;
        }
    }

    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    int fd = connectUnixSocket(socketPath, 3000);
    if (fd < 0) {
        if (jsonOut) {
            std::printf("{\"ok\":false,\"error\":\"daemon_unavailable\"}\n");
        } else {
            std::fprintf(stderr, "lumen-id: 데몬(%s)에 연결할 수 없습니다.\n", socketPath.c_str());
        }
        return 1;
    }

    std::string buf;

    if (cmd == "status") {
        writeJsonLine(fd, "{\"cmd\":\"status\",\"user\":" + jsonQuote(user) + "}");
        auto resp = readJsonLine(fd, buf, 5000);
        ::close(fd);
        if (!resp) {
            if (jsonOut) std::printf("{\"ok\":false,\"error\":\"no_response\"}\n");
            else std::fprintf(stderr, "lumen-id: 응답 없음\n");
            return 1;
        }
        if (jsonOut) {
            std::printf("%s\n", resp->c_str());
            return jsonGetBool(*resp, "ok").value_or(false) ? 0 : 1;
        }
        const bool ok = jsonGetBool(*resp, "ok").value_or(false);
        if (!ok) {
            std::fprintf(stderr, "lumen-id: 오류 (%s)\n", jsonGetString(*resp, "error").value_or("unknown").c_str());
            return 1;
        }
        const bool enabled = jsonGetBool(*resp, "enabled").value_or(false);
        const bool autoDismiss = jsonGetBool(*resp, "autoDismiss").value_or(true);
        const bool cam = jsonGetBool(*resp, "cameraAvailable").value_or(false);
        const std::string camName = jsonGetString(*resp, "cameraName").value_or("");
        const std::string camDev = jsonGetString(*resp, "cameraDevice").value_or("");
        const bool models = jsonGetBool(*resp, "modelsReady").value_or(false);
        const int enrolled = int(jsonGetNumber(*resp, "enrolledCount").value_or(0));
        std::printf("Lumen ID 상태 (%s)\n", user.c_str());
        std::printf("  활성화:      %s\n", enabled ? "켜짐" : "꺼짐");
        std::printf("  자동 해제:   %s\n", autoDismiss ? "켜짐 (인식 시 바로 잠금 해제)" : "꺼짐 (키를 눌러 잠금 해제)");
        std::printf("  IR 카메라:   %s%s\n", cam ? "연결됨" : "없음",
                    cam ? (" (" + camName + ", " + camDev + ")").c_str() : "");
        std::printf("  인식 모델:   %s\n", models ? "준비됨" : "미설치");
        std::printf("  등록된 얼굴: %d개\n", enrolled);
        return 0;
    }

    if (cmd == "enable" || cmd == "disable") {
        const bool enabled = (cmd == "enable");
        writeJsonLine(fd, std::string("{\"cmd\":\"set_enabled\",\"enabled\":") + (enabled ? "true" : "false") + "}");
        auto resp = readJsonLine(fd, buf, 5000);
        ::close(fd);
        if (!resp) return 1;
        if (jsonOut) {
            std::printf("%s\n", resp->c_str());
            return jsonGetBool(*resp, "ok").value_or(false) ? 0 : 1;
        }
        if (jsonGetBool(*resp, "ok").value_or(false)) {
            std::printf("Lumen ID가 %s되었습니다.\n", enabled ? "활성화" : "비활성화");
            return 0;
        }
        std::fprintf(stderr, "lumen-id: 실패 (%s)\n", jsonGetString(*resp, "error").value_or("unknown").c_str());
        return 1;
    }

    if (cmd == "auto-dismiss") {
        if (autoDismissArg.empty()) {
            ::close(fd);
            std::fprintf(stderr, "lumen-id: usage: lumen-id auto-dismiss <on|off> [--json]\n");
            return 2;
        }
        const bool on = (autoDismissArg == "on");
        writeJsonLine(fd, std::string("{\"cmd\":\"set_auto_dismiss\",\"autoDismiss\":") + (on ? "true" : "false") + "}");
        auto resp = readJsonLine(fd, buf, 5000);
        ::close(fd);
        if (!resp) return 1;
        if (jsonOut) {
            std::printf("%s\n", resp->c_str());
            return jsonGetBool(*resp, "ok").value_or(false) ? 0 : 1;
        }
        if (jsonGetBool(*resp, "ok").value_or(false)) {
            std::printf("인식 시 자동 잠금 해제가 %s되었습니다.\n", on ? "켜짐" : "꺼짐");
            return 0;
        }
        std::fprintf(stderr, "lumen-id: 실패 (%s)\n", jsonGetString(*resp, "error").value_or("unknown").c_str());
        return 1;
    }

    if (cmd == "delete") {
        if (!deleteAll && profileId.empty()) deleteAll = true;
        writeJsonLine(fd, "{\"cmd\":\"delete\",\"user\":" + jsonQuote(user) +
                          ",\"id\":" + jsonQuote(profileId) +
                          ",\"all\":" + (deleteAll ? "true" : "false") + "}");
        auto resp = readJsonLine(fd, buf, 5000);
        ::close(fd);
        if (!resp) return 1;
        if (jsonOut) {
            std::printf("%s\n", resp->c_str());
            return jsonGetBool(*resp, "ok").value_or(false) ? 0 : 1;
        }
        if (jsonGetBool(*resp, "ok").value_or(false)) {
            std::printf("등록된 얼굴 데이터가 삭제되었습니다.\n");
            return 0;
        }
        std::fprintf(stderr, "lumen-id: 삭제 실패 (%s)\n", jsonGetString(*resp, "error").value_or("unknown").c_str());
        return 1;
    }

    if (cmd == "enroll") {
        writeJsonLine(fd, "{\"cmd\":\"enroll\",\"user\":" + jsonQuote(user) + ",\"label\":" + jsonQuote(label) + "}");
        std::string shown;
        return followEvents(fd, user, jsonOut, 15000, [&](const std::string &line) -> std::optional<int> {
            const std::string ev = jsonGetString(line, "event").value_or("");
            if (!jsonOut && (ev == "progress" || ev == "frame")) {
                const int step = int(jsonGetNumber(line, "step").value_or(0));
                const int total = int(jsonGetNumber(line, "total").value_or(5));
                const std::string text = "[" + std::to_string(step) + "/" + std::to_string(total) + "] " +
                                         jsonGetString(line, "message").value_or("");
                if (text != shown) std::printf("%s\n", text.c_str());
                shown = text;
            } else if (ev == "enrolled") {
                if (!jsonOut) std::printf("Lumen ID 얼굴 등록 완료!\n");
                return 0;
            } else if (ev == "error" || ev == "cancelled") {
                if (!jsonOut) {
                    const std::string reason = jsonGetString(line, "reason").value_or(ev);
                    const std::string detail = jsonGetString(line, "detail").value_or("");
                    std::fprintf(stderr, "lumen-id: 등록 실패 (%s%s%s)\n", reason.c_str(), detail.empty() ? "" : ": ",
                                 detail.c_str());
                }
                return 1;
            }
            return std::nullopt;
        });
    }

    if (cmd == "test") {
        writeJsonLine(fd, "{\"cmd\":\"verify\",\"user\":" + jsonQuote(user) + ",\"issueApproval\":false,\"telemetry\":" +
                          (jsonOut ? "true" : "false") + "}");
        return followEvents(fd, user, jsonOut, 40000, [&](const std::string &line) -> std::optional<int> {
            const std::string ev = jsonGetString(line, "event").value_or("");
            if (ev == "matched") {
                if (!jsonOut) {
                    const double score = jsonGetNumber(line, "score").value_or(0.0);
                    const int ms = int(jsonGetNumber(line, "elapsedMs").value_or(0));
                    std::printf("Lumen ID 인증 성공! (일치도 %.1f%%, %d ms)\n", score * 100.0, ms);
                }
                return 0;
            }
            if (ev == "not_recognized" || ev == "timeout" || ev == "unavailable" || ev == "cancelled") {
                if (!jsonOut && ev == "not_recognized") {
                    const double best = jsonGetNumber(line, "bestScore").value_or(0.0);
                    std::printf("얼굴을 인식하지 못했습니다 (최고 일치도 %.1f%%)\n", best * 100.0);
                } else if (!jsonOut) {
                    std::printf("인식 종료: %s\n", jsonGetString(line, "reason").value_or(ev).c_str());
                }
                return 1;
            }
            if (!jsonOut && ev == "scanning") std::printf("Lumen ID IR 스캔 중...\n");
            if (!jsonOut && ev == "face_detected") std::printf("얼굴 감지됨, 확인 중...\n");
            return std::nullopt;
        });
    }

    ::close(fd);
    std::fprintf(stderr, "lumen-id: unknown command '%s'\n", cmd.c_str());
    std::fputs(kUsage, stderr);
    return 2;
}
