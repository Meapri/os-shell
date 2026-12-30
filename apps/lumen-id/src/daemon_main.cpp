// lumen-idd: Socket-activated IR facial recognition daemon for Lumen ID.
// Runs on-demand via systemd socket activation (/run/lumen-id/lumen-id.sock) and exits cleanly after idle timeout
// so idle memory usage is 0 MB.
#include "face_engine.hpp"
#include "face_scan.hpp"
#include "ir_camera.hpp"
#include "protocol.hpp"
#include "store.hpp"

#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <future>
#include <iomanip>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

using namespace lumen_id;

constexpr int kDefaultIdleExitSeconds = 30;
constexpr int kApprovalTtlSeconds = 6;
constexpr int kEnrollSeconds = 45;
constexpr int kEnrollAloneSeconds = 15; // without a face: the person has left, so the IR light goes off
constexpr uint32_t kPreviewSide = 96;

std::atomic<bool> gStop{false};

void handleSignal(int) {
    gStop.store(true, std::memory_order_relaxed);
}

std::optional<uid_t> uidOfUser(const std::string &user) {
    if (user.empty()) return std::nullopt;
    passwd pwd{};
    passwd *res = nullptr;
    std::vector<char> buf(16384);
    if (getpwnam_r(user.c_str(), &pwd, buf.data(), buf.size(), &res) != 0 || !res) return std::nullopt;
    return res->pw_uid;
}

std::string formatScore(float score) {
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(4) << score;
    return ss.str();
}

std::string makeProfileId() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    std::ostringstream ss;
    ss << "face-" << std::hex << ms;
    return ss.str();
}

// One line for journald about how a scan went: enough to tell a covered camera from a broken model.
struct ScanLog {
    int looked = 0;   // frames given to the detector
    int withFace = 0;
    float maxScore = 0.0f;
    double meanSum = 0.0;
    int maxP99 = 0;
    std::string error;

    void add(const IrFrame &frame, const std::optional<DetectedFace> &face, const FaceEngine::DetectStats &stats) {
        ++looked;
        withFace += face.has_value();
        maxScore = std::max(maxScore, stats.maxScore);
        meanSum += frame.mean;
        maxP99 = std::max(maxP99, int(frame.p99));
        if (!stats.error.empty()) error = stats.error;
    }

    void print(const char *what, const std::string &result, const IrCamera::Counters &camera, double seconds,
               const std::string &more) const {
        std::fprintf(stderr,
                     "lumen-idd: %s %s after %.1f s: frames=%d lit=%d broken=%d looked=%d faces=%d maxScore=%.2f "
                     "mean=%.1f maxP99=%d%s%s%s\n",
                     what, result.c_str(), seconds, camera.frames, camera.usable, camera.broken, looked, withFace,
                     double(maxScore), looked ? meanSum / looked : 0.0, maxP99, more.c_str(),
                     error.empty() ? "" : " modelError=", error.c_str());
    }
};

double secondsSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// Live telemetry of one frame, with the picture as 96x96 raw greyscale. About 13 KB, and only ever sent to root or to
// the person whose face it is.
std::string frameEvent(const IrFrame *frame, const std::optional<DetectedFace> &face, float maxScore, int step, int total,
                       const char *state, const char *message) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(3) << "{\"event\":\"frame\",\"detected\":" << (face ? "true" : "false")
        << ",\"score\":" << (face ? face->score : maxScore);
    if (face && frame) {
        const float w = float(frame->width), h = float(frame->height);
        out << ",\"cx\":" << (face->x + face->width / 2) / w << ",\"cy\":" << (face->y + face->height / 2) / h
            << ",\"size\":" << std::max(face->width / w, face->height / h);
    }
    out << ",\"step\":" << step << ",\"total\":" << total << ",\"state\":" << jsonQuote(state)
        << ",\"message\":" << jsonQuote(message);
    if (frame) {
        out << ",\"previewSide\":" << kPreviewSide << ",\"preview\":\""
            << base64Encode(downsampleGrey(frame->normalized.data(), frame->width, frame->height, kPreviewSide)) << '"';
    }
    out << '}';
    return out.str();
}

struct PendingApproval {
    std::chrono::steady_clock::time_point expiresAt;
    float score = 0.0f;
};

struct DaemonOptions {
    std::string socketPath = kDefaultSocketPath;
    std::string dataDir = kDefaultDataDir;
    std::string modelDirOverride;
    int idleExitSec = kDefaultIdleExitSeconds;
};

bool parseArgs(int argc, char **argv, DaemonOptions &out) {
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--socket" && i + 1 < argc) out.socketPath = argv[++i];
        else if (arg == "--data-dir" && i + 1 < argc) out.dataDir = argv[++i];
        else if (arg == "--model-dir" && i + 1 < argc) out.modelDirOverride = argv[++i];
        else if (arg == "--idle-exit" && i + 1 < argc) out.idleExitSec = std::max(0, std::atoi(argv[++i]));
        else return false;
    }
    return true;
}

// Check for systemd socket activation (LISTEN_PID + LISTEN_FDS).
int getSystemdListenFd() {
    const char *pidEnv = std::getenv("LISTEN_PID");
    const char *fdsEnv = std::getenv("LISTEN_FDS");
    if (!pidEnv || !fdsEnv) return -1;
    if (std::atol(pidEnv) != long(::getpid())) return -1;
    if (std::atoi(fdsEnv) < 1) return -1;
    constexpr int kSdListenFdsStart = 3;
    int flags = ::fcntl(kSdListenFdsStart, F_GETFD);
    if (flags >= 0) ::fcntl(kSdListenFdsStart, F_SETFD, flags | FD_CLOEXEC);
    return kSdListenFdsStart;
}

int bindListenSocket(const std::string &socketPath) {
    std::error_code ec;
    const auto parent = std::filesystem::path(socketPath).parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        ::chmod(parent.c_str(), 0755);
    }
    ::unlink(socketPath.c_str());

    sockaddr_un addr{};
    if (socketPath.size() >= sizeof(addr.sun_path)) return -1;
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);
    if (::bind(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    ::chmod(socketPath.c_str(), 0666);
    if (::listen(fd, 16) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

class LumenIdDaemon {
public:
    explicit LumenIdDaemon(DaemonOptions opts) : opts_(std::move(opts)), store_(opts_.dataDir) {
        greeterUid_ = uidOfUser("greeter");
    }

    void handleClient(int fd) {
        ucred cred{};
        socklen_t len = sizeof(cred);
        if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) < 0) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"peercred_failed\"}");
            return;
        }

        std::string buf;
        const auto reqLine = readJsonLine(fd, buf, 2000);
        if (!reqLine) return;

        const auto cmd = jsonGetString(*reqLine, "cmd");
        if (!cmd) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"missing_cmd\"}");
            return;
        }

        if (*cmd == "status") {
            handleStatus(fd, cred, *reqLine);
        } else if (*cmd == "verify") {
            handleVerify(fd, cred, *reqLine);
        } else if (*cmd == "consume_approval") {
            handleConsumeApproval(fd, cred, *reqLine);
        } else if (*cmd == "cancel") {
            handleCancel(fd, cred, *reqLine);
        } else if (*cmd == "enroll") {
            handleEnroll(fd, cred, *reqLine);
        } else if (*cmd == "delete") {
            handleDelete(fd, cred, *reqLine);
        } else if (*cmd == "set_enabled") {
            handleSetEnabled(fd, cred, *reqLine);
        } else if (*cmd == "set_auto_dismiss") {
            handleSetAutoDismiss(fd, cred, *reqLine);
        } else {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"unknown_cmd\"}");
        }
    }

private:
    bool canAccessUser(const ucred &cred, const std::string &user) const {
        if (cred.uid == 0) return true;
        if (greeterUid_ && cred.uid == *greeterUid_) return true;
        if (const auto targetUid = uidOfUser(user); targetUid && *targetUid == cred.uid) return true;
        return false;
    }

    bool canIssueApproval(const ucred &cred) const {
        return cred.uid == 0 || (greeterUid_ && cred.uid == *greeterUid_);
    }

    DaemonConfig loadEffectiveConfig() const {
        DaemonConfig cfg = store_.loadConfig();
        if (!opts_.modelDirOverride.empty()) cfg.modelDir = opts_.modelDirOverride;
        return cfg;
    }

    bool ensureEngineLoaded(const DaemonConfig &cfg, std::string *errOut) {
        if (engine_.isLoaded() && loadedModelDir_ == cfg.modelDir) return true;
        FaceEngine::Config fcfg;
        fcfg.yunetModelPath = cfg.modelDir + "/face_detection_yunet_2023mar.onnx";
        fcfg.sfaceModelPath = cfg.modelDir + "/face_recognition_sface_2021dec.onnx";
        if (!engine_.load(fcfg, errOut)) return false;
        loadedModelDir_ = cfg.modelDir;
        return true;
    }

    bool modelsExist(const DaemonConfig &cfg) const {
        std::error_code ec;
        return std::filesystem::is_regular_file(cfg.modelDir + "/face_detection_yunet_2023mar.onnx", ec) &&
               std::filesystem::is_regular_file(cfg.modelDir + "/face_recognition_sface_2021dec.onnx", ec);
    }

    void handleStatus(int fd, const ucred &cred, std::string_view req) {
        const std::string user = jsonGetString(req, "user").value_or("");
        if (!user.empty() && (!isValidUsername(user) || !canAccessUser(cred, user))) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"permission_denied\"}");
            return;
        }
        const DaemonConfig cfg = loadEffectiveConfig();
        const auto cam = discoverIrCamera(cfg.devicePath);
        const bool models = modelsExist(cfg);
        const auto profiles = user.empty() ? std::vector<FaceProfile>{} : store_.loadUserProfiles(user);

        std::ostringstream out;
        out << "{\"ok\":true"
            << ",\"enabled\":" << (cfg.enabled ? "true" : "false")
            << ",\"autoDismiss\":" << (cfg.autoDismiss ? "true" : "false")
            << ",\"cameraAvailable\":" << (cam ? "true" : "false")
            << ",\"cameraDevice\":" << jsonQuote(cam ? cam->devicePath : "")
            << ",\"cameraName\":" << jsonQuote(cam ? cam->cardName : "")
            << ",\"modelsReady\":" << (models ? "true" : "false")
            << ",\"enrolledCount\":" << profiles.size()
            << ",\"threshold\":" << formatScore(cfg.threshold)
            << ",\"profiles\":[";
        for (size_t i = 0; i < profiles.size(); ++i) {
            if (i > 0) out << ',';
            out << "{\"id\":" << jsonQuote(profiles[i].id)
                << ",\"label\":" << jsonQuote(profiles[i].label)
                << ",\"createdAt\":" << profiles[i].createdAt
                << ",\"samples\":" << profiles[i].embeddings.size() << '}';
        }
        out << "]}";
        writeJsonLine(fd, out.str());
    }

    void handleConsumeApproval(int fd, const ucred &cred, std::string_view req) {
        if (cred.uid != 0) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"root_required\"}");
            return;
        }
        const std::string user = jsonGetString(req, "user").value_or("");
        if (!isValidUsername(user)) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"invalid_user\"}");
            return;
        }

        const auto now = std::chrono::steady_clock::now();
        std::lock_guard lock(approvalMutex_);
        auto it = approvals_.find(user);
        if (it == approvals_.end()) {
            writeJsonLine(fd, "{\"ok\":false}");
            return;
        }
        const bool valid = now <= it->second.expiresAt;
        const float score = it->second.score;
        approvals_.erase(it); // Single-use: always erase on check
        if (valid) {
            writeJsonLine(fd, "{\"ok\":true,\"score\":" + formatScore(score) + "}");
        } else {
            writeJsonLine(fd, "{\"ok\":false}");
        }
    }

    void handleCancel(int fd, const ucred &cred, std::string_view req) {
        const std::string user = jsonGetString(req, "user").value_or("");
        if (!user.empty() && !canAccessUser(cred, user)) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"permission_denied\"}");
            return;
        }
        activeCancel_.store(true, std::memory_order_relaxed);
        if (!user.empty()) {
            std::lock_guard lock(approvalMutex_);
            approvals_.erase(user);
        }
        writeJsonLine(fd, "{\"ok\":true}");
    }

    // Watches client socket for disconnect or {"cmd":"cancel"} while camera operation is in flight.
    static std::thread spawnCancelWatcher(int clientFd, std::atomic<bool> &cancelFlag, std::atomic<bool> &doneFlag) {
        return std::thread([clientFd, &cancelFlag, &doneFlag] {
            while (!doneFlag.load(std::memory_order_relaxed) && !cancelFlag.load(std::memory_order_relaxed)) {
                pollfd pfd{clientFd, POLLIN | POLLHUP | POLLERR, 0};
                const int pr = ::poll(&pfd, 1, 40);
                if (pr <= 0) continue;
                if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) {
                    cancelFlag.store(true, std::memory_order_relaxed);
                    return;
                }
                if (pfd.revents & POLLIN) {
                    char buf[256];
                    const ssize_t n = ::recv(clientFd, buf, sizeof(buf), MSG_DONTWAIT);
                    if (n <= 0) {
                        cancelFlag.store(true, std::memory_order_relaxed);
                        return;
                    }
                    std::string_view msg(buf, size_t(n));
                    if (msg.find("cancel") != std::string_view::npos) {
                        cancelFlag.store(true, std::memory_order_relaxed);
                        return;
                    }
                }
            }
        });
    }

    void handleVerify(int fd, const ucred &cred, std::string_view req) {
        const std::string user = jsonGetString(req, "user").value_or("");
        if (!isValidUsername(user) || !canAccessUser(cred, user)) {
            writeJsonLine(fd, "{\"event\":\"unavailable\",\"reason\":\"permission_denied\"}");
            return;
        }
        const bool wantApproval = jsonGetBool(req, "issueApproval").value_or(false) && canIssueApproval(cred);

        const DaemonConfig cfg = loadEffectiveConfig();
        if (!cfg.enabled) {
            writeJsonLine(fd, "{\"event\":\"unavailable\",\"reason\":\"disabled\"}");
            return;
        }
        const auto profiles = store_.loadUserProfiles(user);
        if (profiles.empty()) {
            writeJsonLine(fd, "{\"event\":\"unavailable\",\"reason\":\"not_enrolled\"}");
            return;
        }

        // Clear any stale approval before starting a fresh scan
        {
            std::lock_guard lock(approvalMutex_);
            approvals_.erase(user);
        }

        // The live picture only goes to root and to the person themselves, and only when asked for.
        const auto targetUid = uidOfUser(user);
        const bool telemetry = jsonGetBool(req, "telemetry").value_or(false) &&
                               (cred.uid == 0 || (targetUid && *targetUid == cred.uid));

        std::lock_guard camLock(cameraMutex_);
        activeCancel_.store(false, std::memory_order_relaxed);

        // Open IR camera (starting hardware IR warm-up) concurrently with lazy ONNX model loading.
        IrCamera camera;
        std::string camErr;
        auto camFuture = std::async(std::launch::async, [&] { return camera.open(cfg.devicePath, &camErr); });

        std::string err;
        const bool engineOk = ensureEngineLoaded(cfg, &err);
        const bool camOk = camFuture.get();
        if (!engineOk) {
            camera.close();
            std::fprintf(stderr, "lumen-idd: verify: %s\n", err.c_str());
            writeJsonLine(fd, "{\"event\":\"unavailable\",\"reason\":" + jsonQuote(err) + "}");
            return;
        }
        if (!camOk) {
            std::fprintf(stderr, "lumen-idd: verify: %s\n", camErr.c_str());
            writeJsonLine(fd, "{\"event\":\"unavailable\",\"reason\":" + jsonQuote(camErr) + "}");
            return;
        }

        if (!writeJsonLine(fd, "{\"event\":\"scanning\"}")) return;

        std::atomic<bool> localCancel{false};
        std::atomic<bool> watchDone{false};
        std::thread watcher = spawnCancelWatcher(fd, localCancel, watchDone);

        const auto started = std::chrono::steady_clock::now();
        const auto deadline = started + std::chrono::milliseconds(cfg.timeoutMs);

        bool sentFaceDetected = false;
        bool sawAnyFace = false;
        int consecutiveMatches = 0;
        float bestScore = -1.0f;
        std::string finalEvent;
        ScanLog log;

        while (!gStop.load(std::memory_order_relaxed) &&
               !localCancel.load(std::memory_order_relaxed) &&
               !activeCancel_.load(std::memory_order_relaxed)) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) break;

            const int remMs = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count()
            );
            auto frame = camera.captureUsableFrame(std::min(remMs, 500), &localCancel);
            if (localCancel.load(std::memory_order_relaxed) || activeCancel_.load(std::memory_order_relaxed)) break;
            if (!frame) {
                if (telemetry && !writeJsonLine(fd, frameEvent(nullptr, std::nullopt, 0, 0, 0, "dark", ""))) break;
                continue;
            }

            FaceEngine::DetectStats stats;
            auto face = locateFace(engine_, *frame, stats);
            log.add(*frame, face, stats);
            if (telemetry && !writeJsonLine(fd, frameEvent(&*frame, face, stats.maxScore, 0, 0,
                                                           face ? "ready" : "no_face", ""))) {
                localCancel.store(true, std::memory_order_relaxed);
                break;
            }
            if (!face || !validFaceGeometry(*face)) {
                consecutiveMatches = 0;
                continue;
            }
            // Active-IR anti-spoof guard: on strobed IR hardware, require genuine 850nm reflection contrast
            // (using both whole-frame mean and face-peak p99 so pitch-black rooms at far distance stay reliable).
            if (frame->strobedCamera && frame->activeDelta < 1.0 && frame->activeP99Delta < 16.0) {
                consecutiveMatches = 0;
                continue;
            }

            sawAnyFace = true;
            if (!sentFaceDetected) {
                sentFaceDetected = true;
                if (!writeJsonLine(fd, "{\"event\":\"face_detected\"}")) {
                    localCancel.store(true, std::memory_order_relaxed);
                    break;
                }
            }

            auto emb = engine_.extractEmbedding(frame->normalized.data(), frame->width, frame->height, *face);
            if (!emb) continue;

            const float score = Store::bestSimilarity(profiles, *emb);
            bestScore = std::max(bestScore, score);
            // Two-tier security confirmation:
            //   Tier 1: Strong active-IR reflection + high-confidence match (>= max(threshold+0.16, 0.58)) -> instant 1-frame unlock
            //   Tier 2: Standard / wide-angle / glasses match (>= threshold) -> consecutive multi-frame confirmation
            const float fastThreshold = std::max(cfg.threshold + 0.16f, 0.58f);
            const bool strongIr = frame->strobedCamera && (frame->activeDelta >= 4.0 || frame->activeP99Delta >= 30.0);
            const bool fastVerified = strongIr && score >= fastThreshold;
            if (score >= cfg.threshold) {
                ++consecutiveMatches;
                if (fastVerified || consecutiveMatches >= cfg.requiredMatches) {
                    if (wantApproval) {
                        const int ttlSec = cfg.autoDismiss ? kApprovalTtlSeconds : 120;
                        std::lock_guard lock(approvalMutex_);
                        approvals_[user] = PendingApproval{
                            std::chrono::steady_clock::now() + std::chrono::seconds(ttlSec),
                            score,
                        };
                    }
                    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - started
                    ).count();
                    finalEvent = "{\"event\":\"matched\",\"score\":" + formatScore(score) +
                                 ",\"elapsedMs\":" + std::to_string(elapsedMs) +
                                 ",\"autoDismiss\":" + (cfg.autoDismiss ? "true" : "false") + "}";
                    break;
                }
            } else {
                consecutiveMatches = 0;
            }
        }

        const auto counters = camera.counters();
        camera.close();
        watchDone.store(true, std::memory_order_relaxed);
        if (watcher.joinable()) watcher.join();

        const bool cancelled = localCancel.load(std::memory_order_relaxed) || activeCancel_.load(std::memory_order_relaxed);
        log.print("verify",
                  !finalEvent.empty() ? "matched" : cancelled ? "cancelled" : sawAnyFace ? "not recognized" : "timed out",
                  counters, secondsSince(started),
                  " best=" + formatScore(bestScore) + " threshold=" + formatScore(cfg.threshold));

        if (!finalEvent.empty()) {
            writeJsonLine(fd, finalEvent);
        } else if (cancelled) {
            writeJsonLine(fd, "{\"event\":\"cancelled\"}");
        } else if (sawAnyFace) {
            writeJsonLine(fd, "{\"event\":\"not_recognized\",\"bestScore\":" + formatScore(std::max(0.0f, bestScore)) + "}");
        } else {
            writeJsonLine(fd, "{\"event\":\"timeout\"}");
        }
    }

    void handleEnroll(int fd, const ucred &cred, std::string_view req) {
        if (cred.uid != 0) {
            writeJsonLine(fd, "{\"event\":\"error\",\"reason\":\"root_required\"}");
            return;
        }
        const std::string user = jsonGetString(req, "user").value_or("");
        if (!isValidUsername(user) || !uidOfUser(user)) {
            writeJsonLine(fd, "{\"event\":\"error\",\"reason\":\"invalid_user\"}");
            return;
        }
        const std::string label = jsonGetString(req, "label").value_or("기본 얼굴");

        const auto fail = [&](const std::string &reason) {
            std::fprintf(stderr, "lumen-idd: enroll: %s\n", reason.c_str());
            writeJsonLine(fd, "{\"event\":\"error\",\"reason\":" + jsonQuote(reason) + "}");
        };

        std::lock_guard camLock(cameraMutex_);
        DaemonConfig cfg = loadEffectiveConfig();
        activeCancel_.store(false, std::memory_order_relaxed);

        IrCamera camera;
        std::string camErr;
        auto camFuture = std::async(std::launch::async, [&] { return camera.open(cfg.devicePath, &camErr); });

        std::string err;
        const bool engineOk = ensureEngineLoaded(cfg, &err);
        const bool camOk = camFuture.get();
        if (!engineOk) {
            camera.close();
            return fail(err);
        }
        if (!camOk) return fail(camErr);

        std::atomic<bool> localCancel{false};
        std::atomic<bool> watchDone{false};
        std::thread watcher = spawnCancelWatcher(fd, localCancel, watchDone);
        const auto cancelled = [&] {
            return localCancel.load(std::memory_order_relaxed) || activeCancel_.load(std::memory_order_relaxed) ||
                   gStop.load(std::memory_order_relaxed);
        };
        const auto send = [&](const std::string &line) {
            if (!writeJsonLine(fd, line)) localCancel.store(true, std::memory_order_relaxed);
        };

        const auto started = std::chrono::steady_clock::now();
        const auto deadline = started + std::chrono::seconds(kEnrollSeconds);
        EnrollGuide guide(started);
        ScanLog log;
        auto lastFace = started;
        std::array<int, 10> states{};
        const auto sendProgress = [&] {
            send("{\"event\":\"progress\",\"step\":" + std::to_string(guide.step()) +
                 ",\"total\":" + std::to_string(EnrollGuide::kSteps) + ",\"message\":" + jsonQuote(guide.prompt()) + "}");
        };
        sendProgress();

        while (!guide.finished() && !cancelled() && std::chrono::steady_clock::now() < deadline) {
            auto frame = camera.captureUsableFrame(500, &localCancel);
            if (cancelled()) break;

            FaceEngine::DetectStats stats;
            std::optional<DetectedFace> face;
            if (frame) {
                face = locateFace(engine_, *frame, stats);
                log.add(*frame, face, stats);
                if (!stats.error.empty()) break; // it will not get better
            }
            const auto now = std::chrono::steady_clock::now();
            if (face) lastFace = now;
            if (now - lastFace > std::chrono::seconds(kEnrollAloneSeconds)) break;
            const auto state = guide.assess(frame ? &*frame : nullptr, face, stats.maxScore, now);
            ++states[size_t(state)];
            send(frameEvent(frame ? &*frame : nullptr, face, stats.maxScore, guide.step(), EnrollGuide::kSteps,
                            EnrollGuide::stateName(state), guide.message(state)));
            if (state != EnrollGuide::State::Ready) continue;

            const auto embedding = engine_.extractEmbedding(frame->normalized.data(), frame->width, frame->height, *face);
            if (!embedding) continue;
            const auto result = guide.offer(*embedding, *face, now);
            if (result == EnrollGuide::Offer::Taken || result == EnrollGuide::Offer::StartedOver) sendProgress();
        }

        const auto counters = camera.counters();
        camera.close();
        watchDone.store(true, std::memory_order_relaxed);
        if (watcher.joinable()) watcher.join();

        std::string reasons = " step=" + std::to_string(guide.step()) + "/" + std::to_string(EnrollGuide::kSteps);
        for (size_t i = 0; i < states.size(); ++i) {
            if (states[i] > 0) {
                reasons += std::string(" ") + EnrollGuide::stateName(EnrollGuide::State(i)) + "=" + std::to_string(states[i]);
            }
        }
        log.print("enroll",
                  guide.finished() ? "captured" : cancelled() ? "cancelled" : !log.error.empty() ? "failed" : "timed out",
                  counters, secondsSince(started), reasons);

        if (cancelled()) {
            writeJsonLine(fd, "{\"event\":\"cancelled\"}");
            return;
        }
        if (!log.error.empty()) return fail("model_failed");
        if (!guide.finished()) {
            // Which of the two it was decides what the person should do about it
            const char *detail = counters.usable == 0 ? "dark" : log.withFace == 0 ? "no_face" : "incomplete";
            writeJsonLine(fd, std::string("{\"event\":\"error\",\"reason\":\"timeout\",\"detail\":\"") + detail + "\"}");
            return;
        }

        FaceProfile profile;
        profile.id = makeProfileId();
        profile.label = label.empty() ? "기본 얼굴" : label;
        profile.createdAt = static_cast<int64_t>(std::time(nullptr));
        profile.embeddings = guide.takeSamples();

        if (!store_.addProfile(user, profile, &err)) return fail(err);

        // Ensure config.json exists and is enabled upon enrollment
        cfg.enabled = true;
        store_.saveConfig(cfg, nullptr);

        writeJsonLine(fd, "{\"event\":\"enrolled\",\"id\":" + jsonQuote(profile.id) +
                          ",\"label\":" + jsonQuote(profile.label) +
                          ",\"samples\":" + std::to_string(profile.embeddings.size()) + "}");
    }

    void handleDelete(int fd, const ucred &cred, std::string_view req) {
        if (cred.uid != 0) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"root_required\"}");
            return;
        }
        const std::string user = jsonGetString(req, "user").value_or("");
        const std::string id = jsonGetString(req, "id").value_or("");
        const bool all = jsonGetBool(req, "all").value_or(false);
        std::string err;
        if (!store_.deleteProfile(user, id, all, &err)) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":" + jsonQuote(err) + "}");
            return;
        }
        {
            std::lock_guard lock(approvalMutex_);
            approvals_.erase(user);
        }
        writeJsonLine(fd, "{\"ok\":true}");
    }

    void handleSetEnabled(int fd, const ucred &cred, std::string_view req) {
        if (cred.uid != 0) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"root_required\"}");
            return;
        }
        const auto enabled = jsonGetBool(req, "enabled");
        if (!enabled) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"missing_enabled\"}");
            return;
        }
        DaemonConfig cfg = loadEffectiveConfig();
        cfg.enabled = *enabled;
        std::string err;
        if (!store_.saveConfig(cfg, &err)) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":" + jsonQuote(err) + "}");
            return;
        }
        if (!cfg.enabled) {
            std::lock_guard lock(approvalMutex_);
            approvals_.clear();
        }
        writeJsonLine(fd, std::string("{\"ok\":true,\"enabled\":") + (cfg.enabled ? "true" : "false") + "}");
    }

    void handleSetAutoDismiss(int fd, const ucred &cred, std::string_view req) {
        if (cred.uid != 0) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"root_required\"}");
            return;
        }
        const auto autoDismiss = jsonGetBool(req, "autoDismiss");
        if (!autoDismiss) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"missing_auto_dismiss\"}");
            return;
        }
        DaemonConfig cfg = loadEffectiveConfig();
        cfg.autoDismiss = *autoDismiss;
        std::string err;
        if (!store_.saveConfig(cfg, &err)) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":" + jsonQuote(err) + "}");
            return;
        }
        writeJsonLine(fd, std::string("{\"ok\":true,\"autoDismiss\":") + (cfg.autoDismiss ? "true" : "false") + "}");
    }

    DaemonOptions opts_;
    Store store_;
    FaceEngine engine_;
    std::string loadedModelDir_;
    std::optional<uid_t> greeterUid_;

    std::mutex cameraMutex_;
    std::atomic<bool> activeCancel_{false};

    std::mutex approvalMutex_;
    std::unordered_map<std::string, PendingApproval> approvals_;
};

} // namespace

int main(int argc, char **argv) {
    DaemonOptions opts;
    if (!parseArgs(argc, argv, opts)) {
        std::fprintf(stderr, "usage: lumen-idd [--socket PATH] [--data-dir DIR] [--model-dir DIR] [--idle-exit SEC]\n");
        return 2;
    }

    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGTERM, handleSignal);
    std::signal(SIGINT, handleSignal);

    bool ownedSocket = false;
    int listenFd = getSystemdListenFd();
    if (listenFd < 0) {
        listenFd = bindListenSocket(opts.socketPath);
        if (listenFd < 0) {
            std::fprintf(stderr, "lumen-idd: failed to bind %s: %s\n", opts.socketPath.c_str(), std::strerror(errno));
            return 1;
        }
        ownedSocket = true;
    }

    LumenIdDaemon daemon(opts);
    std::atomic<int> activeClients{0};
    auto lastActivity = std::chrono::steady_clock::now();

    while (!gStop.load(std::memory_order_relaxed)) {
        pollfd pfd{listenFd, POLLIN, 0};
        const int pr = ::poll(&pfd, 1, 500);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            if (opts.idleExitSec > 0 && activeClients.load(std::memory_order_relaxed) == 0) {
                const auto idleSec = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::steady_clock::now() - lastActivity
                ).count();
                if (idleSec >= opts.idleExitSec) break;
            }
            continue;
        }

        int clientFd = ::accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC);
        if (clientFd < 0) continue;

        // A client that stops reading must not keep the camera, and its IR light, on.
        const timeval patience{1, 0};
        ::setsockopt(clientFd, SOL_SOCKET, SO_SNDTIMEO, &patience, sizeof(patience));

        lastActivity = std::chrono::steady_clock::now();
        activeClients.fetch_add(1, std::memory_order_relaxed);
        std::thread([&daemon, &activeClients, &lastActivity, clientFd] {
            daemon.handleClient(clientFd);
            ::close(clientFd);
            lastActivity = std::chrono::steady_clock::now();
            activeClients.fetch_sub(1, std::memory_order_relaxed);
        }).detach();
    }

    ::close(listenFd);
    if (ownedSocket) ::unlink(opts.socketPath.c_str());
    return 0;
}
