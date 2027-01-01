// lumen-idd: Socket-activated IR facial recognition daemon for Lumen ID.
// Runs on-demand via systemd socket activation (/run/lumen-id/lumen-id.sock) and exits cleanly after idle timeout
// so idle memory usage is 0 MB.
#include "face_engine.hpp"
#include "face_scan.hpp"
#include "ir_camera.hpp"
#include "protocol.hpp"
#include "store.hpp"

#include <fcntl.h>
#include <malloc.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <functional>
#include <future>
#include <iomanip>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

using namespace lumen_id;

constexpr int kDefaultIdleExitSeconds = 30;
constexpr int kApprovalTtlSeconds = 6;
// Of a match that waits for a key: os-lock looks at the face again after 10 s, and then PAM has to ask
constexpr int kWaitingApprovalTtlSeconds = 15;
// Connections at once, of one user and of all. Root and the greeter always get in.
constexpr int kMaxClientsPerUser = 8, kMaxClients = 48;
constexpr int kShutdownSeconds = 8; // for what is under way when the daemon ends; loading the models takes the longest
constexpr size_t kMaxLabelBytes = 128;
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

// Goes on while the machine sleeps, unlike steady_clock: an approval must not wait for somebody who opens the lid.
std::chrono::nanoseconds bootTime() {
    timespec now{};
    ::clock_gettime(CLOCK_BOOTTIME, &now);
    return std::chrono::seconds(now.tv_sec) + std::chrono::nanoseconds(now.tv_nsec);
}

// Whole characters only
std::string shortened(std::string text, size_t most) {
    if (text.size() <= most) return text;
    while (most > 0 && (static_cast<unsigned char>(text[most]) & 0xC0) == 0x80) --most;
    text.resize(most);
    return text;
}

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
    std::chrono::nanoseconds expiresAt{}; // bootTime()
    float score = 0.0f;
};

// The client hung up, or wants to stop
bool hasLeft(int fd) {
    pollfd pfd{fd, POLLIN, 0};
    if (::poll(&pfd, 1, 0) <= 0) return false;
    if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) return true;
    char buf[256];
    const ssize_t n = ::recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
    if (n < 0) return errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR;
    return n == 0 || std::string_view(buf, size_t(n)).find("cancel") != std::string_view::npos;
}

// Sets `cancel` as soon as the client has left. Uses an eventfd so it sleeps with 0 wakeups until client activity or stop().
class CancelWatcher {
public:
    CancelWatcher(int fd, std::atomic<bool> &cancel)
        : wakeFd_(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)), thread_([this, fd, &cancel] {
              while (!done_.load(std::memory_order_acquire) && !cancel.load(std::memory_order_relaxed)) {
                  if (wakeFd_ >= 0) {
                      pollfd pfds[2] = {{fd, POLLIN, 0}, {wakeFd_, POLLIN, 0}};
                      if (::poll(pfds, 2, -1) > 0 && (pfds[0].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) && hasLeft(fd)) {
                          cancel.store(true);
                      }
                  } else {
                      pollfd pfd{fd, POLLIN, 0};
                      if (::poll(&pfd, 1, 40) > 0 && hasLeft(fd)) cancel.store(true);
                  }
              }
          }) {}
    ~CancelWatcher() { stop(); }
    CancelWatcher(const CancelWatcher &) = delete;
    CancelWatcher &operator=(const CancelWatcher &) = delete;

    void stop() {
        done_.store(true, std::memory_order_release);
        if (wakeFd_ >= 0) {
            const uint64_t one = 1;
            [[maybe_unused]] const auto _ = ::write(wakeFd_, &one, sizeof(one));
        }
        if (thread_.joinable()) thread_.join();
        if (wakeFd_ >= 0) {
            ::close(wakeFd_);
            wakeFd_ = -1;
        }
    }

private:
    int wakeFd_ = -1;
    std::atomic<bool> done_{false};
    std::thread thread_; // after what it uses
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
    sockaddr_un addr{};
    if (socketPath.empty() || socketPath.size() >= sizeof(addr.sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    std::error_code ec;
    const auto parent = std::filesystem::path(socketPath).parent_path();
    // The mode of a directory that was there already, such as /tmp, is nobody's business here
    if (!parent.empty() && std::filesystem::create_directories(parent, ec)) ::chmod(parent.c_str(), 0755);
    struct stat old{};
    if (::lstat(socketPath.c_str(), &old) == 0 && S_ISSOCK(old.st_mode)) ::unlink(socketPath.c_str());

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

    // Root or the greeter: what a login depends on
    bool isPrivileged(const ucred &cred) const {
        return cred.uid == 0 || (greeterUid_ && cred.uid == *greeterUid_);
    }

    // They are only here: until somebody takes them or they expire, the daemon must not go.
    // Returns ms until the last pending approval expires (0 if none).
    int pendingApprovalRemainingMs() {
        const std::lock_guard lock(approvalMutex_);
        const auto now = bootTime();
        std::erase_if(approvals_, [now](const auto &entry) { return entry.second.expiresAt < now; });
        if (approvals_.empty()) return 0;
        std::chrono::nanoseconds latest = now;
        for (const auto &[user, approval] : approvals_) {
            if (approval.expiresAt > latest) latest = approval.expiresAt;
        }
        const auto ms = std::chrono::ceil<std::chrono::milliseconds>(latest - now).count();
        return int(std::clamp<long long>(ms, 1, 60000));
    }

    void handleClient(int fd, const ucred &cred) {
        std::string buf;
        const auto reqLine = readJsonLine(fd, buf, 2000, 16384);
        if (!reqLine || buf.find("cancel") != std::string::npos) return; // it has changed its mind already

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
        if (isPrivileged(cred)) return true;
        if (const auto targetUid = uidOfUser(user); targetUid && *targetUid == cred.uid) return true;
        return false;
    }

    // The one scan that has the camera
    struct Scan {
        std::string user;
        std::atomic<bool> cancel{false};
    };
    class CameraTurn {
    public:
        // Waits behind another scan for as long as the client does
        CameraTurn(LumenIdDaemon &daemon, int fd, std::string user) : daemon_(daemon), lock_(daemon.cameraMutex_, std::defer_lock) {
            scan.user = std::move(user);
            while (!gStop.load() && !hasLeft(fd)) {
                if (!lock_.try_lock_for(std::chrono::milliseconds(50))) continue;
                const std::lock_guard guard(daemon_.scanMutex_);
                daemon_.scan_ = &scan;
                return;
            }
        }
        ~CameraTurn() {
            if (!lock_.owns_lock()) return;
            const std::lock_guard guard(daemon_.scanMutex_);
            daemon_.scan_ = nullptr;
        }
        CameraTurn(const CameraTurn &) = delete;
        CameraTurn &operator=(const CameraTurn &) = delete;

        bool isMine() const { return lock_.owns_lock(); }
        bool isCancelled() const { return scan.cancel.load() || gStop.load(); }
        Scan scan;

    private:
        LumenIdDaemon &daemon_;
        std::unique_lock<std::timed_mutex> lock_;
    };

    void cancelScan(const std::function<bool(const std::string &user)> &ifOf) {
        const std::lock_guard lock(scanMutex_);
        if (scan_ && ifOf(scan_->user)) scan_->cancel.store(true);
    }

    // A face was deleted, or Lumen ID switched off: whoever is being looked at now was let in by rules that are gone.
    // Empty: everybody.
    void revoke(const std::string &user) {
        {
            const std::lock_guard lock(approvalMutex_);
            ++rules_;
            if (user.empty()) approvals_.clear();
            else approvals_.erase(user);
        }
        cancelScan([&](const std::string &whose) { return user.empty() || whose == user; });
    }

    // Changes the configuration on the disk, and nothing that somebody else has changed meanwhile
    bool updateConfig(const std::function<void(DaemonConfig &)> &change, std::string *errOut) {
        const std::lock_guard lock(storeMutex_);
        DaemonConfig cfg = store_.loadConfig();
        change(cfg);
        return store_.saveConfig(cfg, errOut);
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
        malloc_trim(0);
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

        std::optional<PendingApproval> approval;
        {
            const std::lock_guard lock(approvalMutex_);
            if (const auto it = approvals_.find(user); it != approvals_.end()) {
                if (bootTime() <= it->second.expiresAt) approval = it->second;
                approvals_.erase(it); // Single-use: always erase on check
            }
        }
        writeJsonLine(fd, approval ? "{\"ok\":true,\"score\":" + formatScore(approval->score) + "}" : "{\"ok\":false}");
    }

    void handleCancel(int fd, const ucred &cred, std::string_view req) {
        const std::string user = jsonGetString(req, "user").value_or("");
        if (!user.empty() && (!isValidUsername(user) || !canAccessUser(cred, user))) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":\"permission_denied\"}");
            return;
        }
        // Without a name it is the scan of whoever asks, and never that of somebody else
        cancelScan([&](const std::string &whose) { return user.empty() ? canAccessUser(cred, whose) : whose == user; });
        if (!user.empty()) {
            const std::lock_guard lock(approvalMutex_);
            approvals_.erase(user);
        }
        writeJsonLine(fd, "{\"ok\":true}");
    }

    void handleVerify(int fd, const ucred &cred, std::string_view req) {
        const std::string user = jsonGetString(req, "user").value_or("");
        if (!isValidUsername(user) || !canAccessUser(cred, user)) {
            writeJsonLine(fd, "{\"event\":\"unavailable\",\"reason\":\"permission_denied\"}");
            return;
        }
        const bool wantApproval = jsonGetBool(req, "issueApproval").value_or(false) && isPrivileged(cred);

        // The live picture only goes to root and to the person themselves, and only when asked for.
        const auto targetUid = uidOfUser(user);
        const bool telemetry = jsonGetBool(req, "telemetry").value_or(false) &&
                               (cred.uid == 0 || (targetUid && *targetUid == cred.uid));

        // Without a camera that is free, to say at once what is missing. What counts is read again below.
        const auto refuses = [&](const DaemonConfig &cfg, const std::vector<FaceProfile> &profiles) {
            if (cfg.enabled && !profiles.empty()) return false;
            writeJsonLine(fd, std::string("{\"event\":\"unavailable\",\"reason\":\"") + (cfg.enabled ? "not_enrolled" : "disabled") + "\"}");
            return true;
        };
        if (refuses(loadEffectiveConfig(), store_.loadUserProfiles(user))) return;

        CameraTurn turn(*this, fd, user);
        if (!turn.isMine()) return;

        // Clear any stale approval before starting a fresh scan
        uint64_t rules = 0;
        {
            const std::lock_guard lock(approvalMutex_);
            approvals_.erase(user);
            rules = rules_; // before they are read
        }
        const DaemonConfig cfg = loadEffectiveConfig();
        const auto profiles = store_.loadUserProfiles(user);
        if (refuses(cfg, profiles)) return;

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

        auto &cancel = turn.scan.cancel;
        CancelWatcher watcher(fd, cancel);

        const auto started = std::chrono::steady_clock::now();
        const auto deadline = started + std::chrono::milliseconds(cfg.timeoutMs);

        bool sentFaceDetected = false;
        bool sawAnyFace = false;
        int consecutiveMatches = 0;
        float bestScore = -1.0f;
        std::string finalEvent;
        ScanLog log;
        IrFrame frame;

        while (!turn.isCancelled() && !camera.isLost()) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) break;

            const int remMs = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count()
            );
            const bool gotFrame = camera.captureUsableFrame(std::min(remMs, 500), frame, &cancel);
            if (turn.isCancelled()) break;
            if (!gotFrame) {
                if (telemetry && !writeJsonLine(fd, frameEvent(nullptr, std::nullopt, 0, 0, 0, "dark", ""))) break;
                continue;
            }

            FaceEngine::DetectStats stats;
            auto face = locateFace(engine_, frame, stats);
            log.add(frame, face, stats);
            if (telemetry && !writeJsonLine(fd, frameEvent(&frame, face, stats.maxScore, 0, 0,
                                                           face ? "ready" : "no_face", ""))) {
                cancel.store(true);
                break;
            }
            if (!face || !validFaceGeometry(*face)) {
                consecutiveMatches = 0;
                continue;
            }
            // Active-IR anti-spoof guard: on strobed IR hardware, require genuine 850nm reflection contrast
            // (using both whole-frame mean and face-peak p99 so pitch-black rooms at far distance stay reliable).
            if (frame.strobedCamera && frame.activeDelta < 1.0 && frame.activeP99Delta < 16.0) {
                consecutiveMatches = 0;
                continue;
            }

            sawAnyFace = true;
            if (!sentFaceDetected) {
                sentFaceDetected = true;
                if (!writeJsonLine(fd, "{\"event\":\"face_detected\"}")) {
                    cancel.store(true);
                    break;
                }
            }

            auto emb = engine_.extractEmbedding(frame.normalized.data(), frame.width, frame.height, *face);
            if (!emb) {
                consecutiveMatches = 0;
                continue;
            }

            const float score = Store::bestSimilarity(profiles, *emb);
            bestScore = std::max(bestScore, score);
            // Two-tier security confirmation:
            //   Tier 1: Strong active-IR reflection + high-confidence match (>= max(threshold+0.16, 0.58)) -> instant 1-frame unlock
            //   Tier 2: Standard / wide-angle / glasses match (>= threshold) -> consecutive multi-frame confirmation
            const float fastThreshold = std::max(cfg.threshold + 0.16f, 0.58f);
            const bool strongIr = frame.strobedCamera && (frame.activeDelta >= 4.0 || frame.activeP99Delta >= 30.0);
            const bool fastVerified = strongIr && score >= fastThreshold;
            if (score >= cfg.threshold) {
                ++consecutiveMatches;
                if (fastVerified || consecutiveMatches >= cfg.requiredMatches) {
                    {
                        const std::lock_guard lock(approvalMutex_);
                        if (turn.isCancelled() || rules != rules_) {
                            cancel.store(true);
                            break;
                        }
                        if (wantApproval) {
                            const int ttl = cfg.autoDismiss ? kApprovalTtlSeconds : kWaitingApprovalTtlSeconds;
                            approvals_[user] = {bootTime() + std::chrono::seconds(ttl), score};
                        }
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
        watcher.stop();
        std::vector<uint8_t>().swap(frame.raw);
        std::vector<uint8_t>().swap(frame.normalized);
        engine_.trimScratch();
        malloc_trim(0);

        const bool cancelled = turn.isCancelled();
        log.print("verify",
                  !finalEvent.empty() ? "matched" : cancelled ? "cancelled" : camera.isLost() ? "lost the camera" : sawAnyFace ? "not recognized" : "timed out",
                  counters, secondsSince(started),
                  " best=" + formatScore(bestScore) + " threshold=" + formatScore(cfg.threshold));

        if (!finalEvent.empty()) {
            if (!writeJsonLine(fd, finalEvent) && wantApproval) { // nobody is there to make use of it
                const std::lock_guard lock(approvalMutex_);
                approvals_.erase(user);
            }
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
        const std::string label = shortened(jsonGetString(req, "label").value_or("기본 얼굴"), kMaxLabelBytes);

        const auto fail = [&](const std::string &reason) {
            std::fprintf(stderr, "lumen-idd: enroll: %s\n", reason.c_str());
            writeJsonLine(fd, "{\"event\":\"error\",\"reason\":" + jsonQuote(reason) + "}");
        };

        CameraTurn turn(*this, fd, user);
        if (!turn.isMine()) return;
        const DaemonConfig cfg = loadEffectiveConfig();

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

        auto &cancel = turn.scan.cancel;
        CancelWatcher watcher(fd, cancel);
        const auto cancelled = [&] { return turn.isCancelled(); };
        const auto send = [&](const std::string &line) {
            if (!writeJsonLine(fd, line)) cancel.store(true);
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

        IrFrame frame;
        while (!guide.finished() && !cancelled() && std::chrono::steady_clock::now() < deadline) {
            const bool gotFrame = camera.captureUsableFrame(500, frame, &cancel);
            if (cancelled() || camera.isLost()) break;

            FaceEngine::DetectStats stats;
            std::optional<DetectedFace> face;
            if (gotFrame) {
                face = locateFace(engine_, frame, stats);
                log.add(frame, face, stats);
                if (!stats.error.empty()) break; // it will not get better
            }
            const auto now = std::chrono::steady_clock::now();
            if (face) lastFace = now;
            if (now - lastFace > std::chrono::seconds(kEnrollAloneSeconds)) break;
            const auto state = guide.assess(gotFrame ? &frame : nullptr, face, stats.maxScore, now);
            ++states[size_t(state)];
            send(frameEvent(gotFrame ? &frame : nullptr, face, stats.maxScore, guide.step(), EnrollGuide::kSteps,
                            EnrollGuide::stateName(state), guide.message(state)));
            if (state != EnrollGuide::State::Ready) continue;

            const auto embedding = engine_.extractEmbedding(frame.normalized.data(), frame.width, frame.height, *face);
            if (!embedding) continue;
            const auto result = guide.offer(*embedding, *face, now);
            if (result == EnrollGuide::Offer::Taken || result == EnrollGuide::Offer::StartedOver) sendProgress();
        }

        const auto counters = camera.counters();
        camera.close();
        watcher.stop();
        std::vector<uint8_t>().swap(frame.raw);
        std::vector<uint8_t>().swap(frame.normalized);
        engine_.trimScratch();
        malloc_trim(0);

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
        if (camera.isLost()) return fail("IR camera disconnected");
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

        bool saved = false;
        {
            const std::lock_guard lock(storeMutex_);
            saved = store_.addProfile(user, profile, &err);
        }
        if (!saved) return fail(err);

        // Ensure config.json exists and is enabled upon enrollment
        if (!updateConfig([](DaemonConfig &now) { now.enabled = true; }, &err)) {
            std::fprintf(stderr, "lumen-idd: enroll: the configuration was not saved: %s\n", err.c_str());
        }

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
        bool deleted = false;
        {
            const std::lock_guard lock(storeMutex_);
            deleted = store_.deleteProfile(user, id, all, &err);
        }
        if (!deleted) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":" + jsonQuote(err) + "}");
            return;
        }
        revoke(user);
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
        std::string err;
        if (!updateConfig([&](DaemonConfig &cfg) { cfg.enabled = *enabled; }, &err)) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":" + jsonQuote(err) + "}");
            return;
        }
        if (!*enabled) revoke({});
        writeJsonLine(fd, std::string("{\"ok\":true,\"enabled\":") + (*enabled ? "true" : "false") + "}");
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
        std::string err;
        if (!updateConfig([&](DaemonConfig &cfg) { cfg.autoDismiss = *autoDismiss; }, &err)) {
            writeJsonLine(fd, "{\"ok\":false,\"error\":" + jsonQuote(err) + "}");
            return;
        }
        writeJsonLine(fd, std::string("{\"ok\":true,\"autoDismiss\":") + (*autoDismiss ? "true" : "false") + "}");
    }

    const DaemonOptions opts_;
    const Store store_;
    std::mutex storeMutex_; // for reading, changing and writing

    std::timed_mutex cameraMutex_; // with it:
    FaceEngine engine_;
    std::string loadedModelDir_;

    std::optional<uid_t> greeterUid_;

    std::mutex scanMutex_;
    Scan *scan_ = nullptr;

    std::mutex approvalMutex_; // with it:
    std::unordered_map<std::string, PendingApproval> approvals_;
    uint64_t rules_ = 0; // how often they were changed to somebody's disadvantage
};

// The connections, each with a thread of its own. Only the main thread uses it.
class Clients {
public:
    explicit Clients(LumenIdDaemon &daemon, int doneWakeFd) : daemon_(daemon), doneWakeFd_(doneWakeFd) {}

    void accept(int listenFd) {
        const int fd = ::accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd < 0) {
            // Out of descriptors, say: the connection stays where it is, and poll() would report it again at once
            if (errno != EAGAIN && errno != EINTR && errno != ECONNABORTED) ::poll(nullptr, 0, 100);
            return;
        }
        ucred cred{};
        socklen_t size = sizeof(cred);
        if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &size) < 0) {
            ::close(fd);
            return;
        }
        reap();
        const auto ofUser = std::ranges::count_if(all_, [&](const auto &client) { return client->uid == cred.uid; });
        if (!daemon_.isPrivileged(cred) && (ofUser >= kMaxClientsPerUser || int(all_.size()) >= kMaxClients)) {
            writeJsonLine(fd, "{\"ok\":false,\"event\":\"unavailable\",\"error\":\"busy\",\"reason\":\"busy\"}", 0);
            ::close(fd);
            return;
        }
        const auto &client = all_.emplace_back(std::make_unique<Client>());
        client->uid = cred.uid;
        try {
            client->thread = std::thread([&daemon = daemon_, &done = client->done, wakeFd = doneWakeFd_, fd, cred] {
                try {
                    daemon.handleClient(fd, cred);
                } catch (const std::exception &error) { // one request fails, and not the daemon
                    std::fprintf(stderr, "lumen-idd: %s\n", error.what());
                }
                ::close(fd);
                done.store(true, std::memory_order_release);
                if (wakeFd >= 0) {
                    const uint64_t one = 1;
                    [[maybe_unused]] const auto _ = ::write(wakeFd, &one, sizeof(one));
                }
            });
        } catch (const std::system_error &error) {
            std::fprintf(stderr, "lumen-idd: no thread for a client: %s\n", error.what());
            ::close(fd);
            all_.pop_back();
        }
    }

    // Lets go of those that are done. Whether there are others.
    bool reap() {
        std::erase_if(all_, [](const auto &client) {
            if (!client->done.load(std::memory_order_acquire)) return false;
            client->thread.join();
            return true;
        });
        return !all_.empty();
    }

private:
    struct Client {
        uid_t uid = 0;
        std::atomic<bool> done{false};
        std::thread thread;
    };
    LumenIdDaemon &daemon_;
    int doneWakeFd_ = -1;
    std::vector<std::unique_ptr<Client>> all_;
};

} // namespace

int main(int argc, char **argv) {
    // Keep glibc to one malloc arena so transient client/ONNX threads do not retain private arenas.
    mallopt(M_ARENA_MAX, 1);

    DaemonOptions opts;
    if (!parseArgs(argc, argv, opts)) {
        std::fprintf(stderr, "usage: lumen-idd [--socket PATH] [--data-dir DIR] [--model-dir DIR] [--idle-exit SEC]\n");
        return 2;
    }

    std::signal(SIGPIPE, SIG_IGN);
    struct sigaction sa{};
    sa.sa_handler = handleSignal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; // no SA_RESTART so idle poll() wakes immediately on SIGTERM/SIGINT
    ::sigaction(SIGTERM, &sa, nullptr);
    ::sigaction(SIGINT, &sa, nullptr);

    bool ownedSocket = false;
    int listenFd = getSystemdListenFd();
    if (listenFd < 0) {
        listenFd = bindListenSocket(opts.socketPath);
        if (listenFd < 0) {
            std::fprintf(stderr, "lumen-idd: failed to bind %s: %s\n", opts.socketPath.c_str(), std::strerror(errno));
            return 1;
        }
        ownedSocket = true;
    } else {
        ::fcntl(listenFd, F_SETFL, ::fcntl(listenFd, F_GETFL) | O_NONBLOCK);
    }

    const int doneWakeFd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    LumenIdDaemon daemon(opts);
    Clients clients(daemon, doneWakeFd);
    auto lastActivity = std::chrono::steady_clock::now();

    while (!gStop.load()) {
        const bool activeClients = clients.reap();
        const int approvalMs = daemon.pendingApprovalRemainingMs();
        if (activeClients || approvalMs > 0) lastActivity = std::chrono::steady_clock::now();

        int timeoutMs = -1;
        if (activeClients) {
            timeoutMs = doneWakeFd >= 0 ? -1 : 500;
        } else if (approvalMs > 0) {
            timeoutMs = approvalMs;
        } else if (opts.idleExitSec > 0) {
            const double elapsed = secondsSince(lastActivity);
            if (elapsed >= opts.idleExitSec) break;
            timeoutMs = std::max(1, int(std::ceil((double(opts.idleExitSec) - elapsed) * 1000.0)));
        }

        pollfd pfds[2] = {{listenFd, POLLIN, 0}, {doneWakeFd, POLLIN, 0}};
        const nfds_t nfds = doneWakeFd >= 0 ? 2 : 1;
        const int pr = ::poll(pfds, nfds, timeoutMs);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr > 0) {
            if (doneWakeFd >= 0 && (pfds[1].revents & POLLIN)) {
                uint64_t drained = 0;
                while (::read(doneWakeFd, &drained, sizeof(drained)) > 0) {}
                clients.reap();
                lastActivity = std::chrono::steady_clock::now();
            }
            if (pfds[0].revents & (POLLERR | POLLNVAL)) break;
            if (pfds[0].revents & POLLIN) {
                clients.accept(listenFd);
                lastActivity = std::chrono::steady_clock::now();
            }
        }
    }

    // With systemd's socket, whoever comes now waits there for the next daemon.
    ::close(listenFd);
    if (ownedSocket) ::unlink(opts.socketPath.c_str());

    // Everything a client's thread uses is on this stack, so they go first. All of them watch gStop.
    gStop.store(true);
    const auto stopping = std::chrono::steady_clock::now();
    while (clients.reap()) {
        if (secondsSince(stopping) > kShutdownSeconds) {
            std::fprintf(stderr, "lumen-idd: a client is still busy, ending anyway\n");
            ::_exit(0); // the kernel stops the camera
        }
        ::poll(nullptr, 0, 10);
    }
    if (doneWakeFd >= 0) ::close(doneWakeFd);
    return 0;
}
