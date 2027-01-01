#include "face_engine.hpp"
#include "face_scan.hpp"
#include "ir_camera.hpp"
#include "protocol.hpp"
#include "store.hpp"

#include <fcntl.h>
#include <poll.h>
#include <security/pam_appl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

int gChecks = 0;
int gFailed = 0;

#define CHECK(expr)                                                                                 \
    do {                                                                                            \
        ++gChecks;                                                                                  \
        if (!(expr)) {                                                                              \
            ++gFailed;                                                                              \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                    \
        }                                                                                           \
    } while (0)

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// Goes away with the object, also when a check before its end failed
struct TempDir {
    std::string path = (std::filesystem::temp_directory_path() / "lumen-id-XXXXXX").string();
    TempDir() {
        if (!::mkdtemp(path.data())) std::abort();
    }
    ~TempDir() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
    TempDir(const TempDir &) = delete;
    std::string write(const std::string &name, const std::string &text) const {
        const auto file = std::filesystem::path(path) / name;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
        return file;
    }
};

int listenAt(const std::string &path, int backlog) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    CHECK(::bind(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0 && ::listen(fd, backlog) == 0);
    return fd;
}

void testProtocolJson() {
    const std::string sample = "{\"cmd\":\"verify\",\"user\":\"naen\",\"issueApproval\":true,\"score\":0.7125,\"msg\":\"hi \\\"there\\\"\"}";
    CHECK(lumen_id::jsonGetString(sample, "cmd") == "verify");
    CHECK(lumen_id::jsonGetString(sample, "user") == "naen");
    CHECK(lumen_id::jsonGetString(sample, "msg") == "hi \"there\"");
    CHECK(lumen_id::jsonGetBool(sample, "issueApproval") == true);
    CHECK(std::fabs(lumen_id::jsonGetNumber(sample, "score").value_or(0.0) - 0.7125) < 1e-6);
    CHECK(!lumen_id::jsonGetString(sample, "missing").has_value());

    CHECK(lumen_id::isValidUsername("naen"));
    CHECK(lumen_id::isValidUsername("user_1-a.b"));
    CHECK(!lumen_id::isValidUsername(""));
    CHECK(!lumen_id::isValidUsername(".."));
    CHECK(!lumen_id::isValidUsername("../root"));
    CHECK(!lumen_id::isValidUsername("a/b"));
    CHECK(!lumen_id::isValidUsername(std::string_view("root\0", 5)));
    CHECK(!lumen_id::isValidUsername("\xEA\xB0\x80"));
}

void testMalformedJsonSaysNothing() {
    using namespace lumen_id;
    for (const char *text : {"", "{", "ok", "[\"ok\":true]", "{\"ok\":truex}", "{\"ok\":\"true\"}", "{\"ok\":1}", "{\"a\":{\"ok\":true}}",
                             "{\"ok\"true}", "{\"error\":\"\\\"ok\\\":true\"}", "\"ok\":true", "{\"ok\":"}) {
        CHECK(!jsonGetBool(text, "ok").value_or(false));
    }
    CHECK(jsonGetBool(" {\"ok\" : true }", "ok") == true);
    for (const char *text : {"{\"n\":nan}", "{\"n\":inf}", "{\"n\":1e999}", "{\"n\":}", "{\"n\":\"1\"}"}) CHECK(!jsonGetNumber(text, "n"));

    // What Python and others write for anything but ASCII
    CHECK(jsonGetString("{\"s\":\"\\uae30\\ubcf8 \\ud83d\\ude00\\u0007\"}", "s") == "기본 😀\a");
    for (const char *text : {"{\"s\":\"\\u12\"}", "{\"s\":\"\\uzzzz\"}", "{\"s\":\"\\ud83d\"}", "{\"s\":\"\\ude00\"}", "{\"s\":\"\\u0000\"}",
                             "{\"s\":\"open", "{\"s\":\"\\q\"}"}) {
        CHECK(!jsonGetString(text, "s"));
    }
    const std::string odd = "a\"\\\n\x01한";
    CHECK(jsonGetString("{\"s\":" + jsonQuote(odd) + "}", "s") == odd);
}

void testSocketsKeepTheirTime() {
    using namespace lumen_id;
    TempDir dir;
    // A listener that nobody serves: after some connections the next one has to wait, and gives up
    const int listener = listenAt(dir.path + "/full.sock", 0);
    std::vector<int> waiting;
    const auto began = Clock::now();
    for (int fd; waiting.size() < 8 && (fd = connectUnixSocket(dir.path + "/full.sock", 150)) >= 0;) waiting.push_back(fd);
    CHECK(!waiting.empty() && waiting.size() < 8);
    CHECK(Clock::now() - began >= 140ms && Clock::now() - began < 1s);
    for (const int fd : waiting) ::close(fd);
    ::close(listener);

    int pair[2];
    CHECK(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) == 0);
    CHECK(isPeerTrusted(pair[0]));
    std::string buffer;
    // Parts of a line come together, and the rest stays for later
    CHECK(::send(pair[1], "one", 3, 0) == 3);
    std::thread late([fd = pair[1]] {
        std::this_thread::sleep_for(30ms);
        [[maybe_unused]] const auto sent = ::send(fd, "\r\ntwo\nthr", 9, 0);
    });
    CHECK(readJsonLine(pair[0], buffer, 1000) == "one");
    late.join();
    CHECK(readJsonLine(pair[0], buffer, 1000) == "two");
    auto start = Clock::now();
    CHECK(!readJsonLine(pair[0], buffer, 80));
    CHECK(Clock::now() - start >= 75ms && Clock::now() - start < 500ms);
    CHECK(buffer == "thr");
    // Too long a line
    buffer.clear();
    CHECK(::send(pair[1], std::string(9000, 'x').c_str(), 9000, 0) == 9000);
    CHECK(!readJsonLine(pair[0], buffer, 1000, 4096));
    CHECK(buffer.size() <= 2 * 4096);

    // Somebody who takes a little now and then does not hold us up, whether the descriptor blocks or not
    std::atomic<bool> done = false;
    std::thread dripping([&, fd = pair[1]] {
        char some[512];
        while (!done) {
            [[maybe_unused]] const auto size = ::recv(fd, some, sizeof(some), MSG_DONTWAIT);
            std::this_thread::sleep_for(20ms);
        }
    });
    start = Clock::now();
    CHECK(!writeJsonLine(pair[0], std::string(8 << 20, 'y'), 300));
    CHECK(Clock::now() - start < 800ms);
    done = true;
    dripping.join();
    ::close(pair[1]);
    CHECK(!writeJsonLine(pair[0], "{}"));
    ::close(pair[0]);
}

void testCameraNames() {
    for (const char *name : {"HP FHD Camera: HP IR Camera", "ir", "Integrated_Webcam_IR", "Camera IR-0"}) CHECK(lumen_id::isIrCameraName(name));
    for (const char *name : {"", "OBS Virtual Camera", "HP FHD Camera", "First", "IRIS", "i r"}) CHECK(!lumen_id::isIrCameraName(name));
}

void testStrobeFilterAndNormalization() {
    const uint32_t W = 64, H = 64;
    std::vector<uint8_t> dark(W * H, 0);
    std::vector<uint8_t> mid(W * H, 8);
    std::vector<uint8_t> bright(W * H, 5);
    // Simulate active-IR illuminated face occupying ~15% of frame
    for (uint32_t y = 16; y < 44; ++y) {
        for (uint32_t x = 20; x < 44; ++x) {
            bright[y * W + x] = static_cast<uint8_t>(110 + ((x + y) % 90));
        }
    }

    lumen_id::IrFrame fDark, fMid, fBright;
    lumen_id::analyzeAndNormalizeIrFrame(dark.data(), W, H, fDark);
    lumen_id::analyzeAndNormalizeIrFrame(mid.data(), W, H, fMid);
    lumen_id::analyzeAndNormalizeIrFrame(bright.data(), W, H, fBright);

    CHECK(fDark.mean < 1.0);
    CHECK(fBright.p95 >= 110);
    CHECK(fBright.normalized[30 * W + 30] > 150);

    lumen_id::StrobeFilter filter;
    CHECK(!filter.accept(fDark));
    CHECK(filter.accept(fBright));
    CHECK(fBright.strobedCamera);
    CHECK(fBright.activeDelta > 15.0);
    CHECK(!filter.accept(fDark));
    CHECK(!filter.accept(fMid)); // nothing in it is lit
    CHECK(filter.accept(fBright));

    // The short exposure of a 3-frame cadence is dimmer but holds the detail that the long one blows out
    std::vector<uint8_t> dimmed(bright);
    for (auto &v : dimmed) v = uint8_t(v / 4);
    lumen_id::IrFrame fShort;
    lumen_id::analyzeAndNormalizeIrFrame(dimmed.data(), W, H, fShort);
    CHECK(filter.accept(fShort));

    // Pitch-black room at far distance: 95% background is 0, small face reflects IR at 32 (low mean < 2, strong p99!)
    filter.reset();
    CHECK(!filter.accept(fDark));
    std::vector<uint8_t> nightFar(W * H, 0);
    for (uint32_t y = 24; y < 38; ++y) {
        for (uint32_t x = 25; x < 39; ++x) nightFar[y * W + x] = 32;
    }
    lumen_id::IrFrame fNightFar;
    lumen_id::analyzeAndNormalizeIrFrame(nightFar.data(), W, H, fNightFar);
    CHECK(fNightFar.mean < 2.0 && fNightFar.p99 >= 32);
    CHECK(filter.accept(fNightFar));
    CHECK(fNightFar.activeP99Delta >= 30.0);
    CHECK(fNightFar.normalized[30 * W + 30] > 200);
}

// Face at 20..90 with specular peaks at 255 on a dark background, as the HP camera delivers it
void testToneMappingLiftsFaceUnderSpecularPeaks() {
    const uint32_t W = 100, H = 100;
    std::vector<uint8_t> raw(W * H, 4);
    for (uint32_t y = 20; y < 80; ++y) {
        for (uint32_t x = 20; x < 80; ++x) raw[y * W + x] = uint8_t(20 + (x + y) % 70);
    }
    for (uint32_t y = 25; y < 40; ++y) {
        for (uint32_t x = 40; x < 55; ++x) raw[y * W + x] = 255;
    }
    lumen_id::IrFrame frame;
    lumen_id::analyzeAndNormalizeIrFrame(raw.data(), W, H, frame);
    CHECK(frame.p99 == 255);
    CHECK(frame.saturated > 0.02 && frame.saturated < 0.03);
    uint64_t sum = 0, count = 0;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] >= 20 && raw[i] < 90) sum += frame.normalized[i], ++count;
    }
    CHECK(sum / count > 95);                 // a straight line leaves it at 50
    CHECK(frame.normalized[0] < 10);         // and the background stays dark
    CHECK(frame.normalized[30 * W + 45] == 255);

    const auto equalized = lumen_id::equalizeLocalContrast(raw.data(), W, H);
    CHECK(equalized.size() == raw.size());
    CHECK(equalized[60 * W + 60] > raw[60 * W + 60]);

    const auto small = lumen_id::downsampleGrey(raw.data(), W, H, 10);
    CHECK(small.size() == 100 && small[0] == 4 && small[3 * 10 + 4] == 255);
}

void testBase64() {
    const auto encode = [](std::string_view text) { return lumen_id::base64Encode({text.begin(), text.end()}); };
    CHECK(encode("") == "" && encode("f") == "Zg==" && encode("fo") == "Zm8=" && encode("foo") == "Zm9v");
    CHECK(lumen_id::base64Encode({255, 254, 253}) == "//79");
}

lumen_id::DetectedFace faceAt(float cx, float cy, float side, float yaw = 0.0f, float pitch = 0.5f) {
    lumen_id::DetectedFace face;
    face.x = cx - side / 2;
    face.y = cy - side / 2;
    face.width = face.height = side;
    face.score = 0.9f;
    const float eyes = side * 0.4f, top = cy - side * 0.1f, mouth = side * 0.4f;
    face.landmarks = {{{cx - eyes / 2, top}, {cx + eyes / 2, top}, {cx + yaw * eyes, top + pitch * mouth},
                       {cx - eyes * 0.4f, top + mouth}, {cx + eyes * 0.4f, top + mouth}}};
    return face;
}

void testEnrollGuide() {
    using lumen_id::EnrollGuide;
    using State = EnrollGuide::State;
    using Offer = EnrollGuide::Offer;

    const auto left = lumen_id::estimatePose(faceAt(180, 180, 160, 0.2f, 0.4f));
    CHECK(std::fabs(left.yaw - 0.2f) < 1e-3f && std::fabs(left.pitch - 0.4f) < 1e-3f);
    // A tilted head is not a turned one
    auto tilted = faceAt(0, 0, 160, 0.2f, 0.4f);
    for (auto &p : tilted.landmarks) p = {p.x * 0.866f - p.y * 0.5f, p.x * 0.5f + p.y * 0.866f};
    CHECK(std::fabs(lumen_id::estimatePose(tilted).yaw - 0.2f) < 1e-2f);

    lumen_id::IrFrame frame;
    frame.width = frame.height = 360;
    frame.raw.assign(360 * 360, 60);
    lumen_id::Embedding me{}, stranger{};
    me[0] = 1.0f;
    stranger[1] = 1.0f;

    auto now = EnrollGuide::Clock::time_point{} + 1h;
    EnrollGuide guide(now);
    const auto front = faceAt(180, 180, 160);
    CHECK(lumen_id::validFaceGeometry(front));
    auto badGeom = front;
    badGeom.landmarks[2].y = badGeom.landmarks[0].y - 10.0f; // nose above eyes
    CHECK(!lumen_id::validFaceGeometry(badGeom));
    const auto assess = [&](const std::optional<lumen_id::DetectedFace> &face, float score = 0.9f) {
        return guide.assess(&frame, face, score, now);
    };
    CHECK(guide.assess(nullptr, std::nullopt, 0, now) == State::Dark);
    CHECK(assess(std::nullopt, 0.1f) == State::NoFace);
    CHECK(assess(std::nullopt, 0.5f) == State::Faint);
    CHECK(assess(faceAt(180, 180, 50)) == State::TooFar);
    CHECK(assess(faceAt(180, 180, 350)) == State::TooNear);
    CHECK(assess(faceAt(25, 180, 100)) == State::OffCenter);
    CHECK(assess(faceAt(180, 180, 160, 0.5f)) == State::Turn);
    lumen_id::IrFrame glare = frame;
    glare.raw.assign(glare.raw.size(), 255);
    CHECK(guide.assess(&glare, front, 0.9f, now) == State::Glare);

    // The first sample needs two frames that agree
    CHECK(assess(front) == State::Ready);
    CHECK(guide.offer(me, front, now) == Offer::Unsteady);
    CHECK(guide.offer(stranger, front, now) == Offer::Unsteady);
    CHECK(guide.offer(me, front, now) == Offer::Unsteady);
    CHECK(guide.offer(me, front, now) == Offer::Taken && guide.step() == 1);
    CHECK(assess(front) == State::Settle);

    now += 400ms;
    CHECK(assess(front) == State::Turn);
    CHECK(assess(faceAt(180, 180, 160, -0.2f)) == State::Turn); // the wrong way
    CHECK(assess(faceAt(180, 180, 160, 0.2f)) == State::Ready);
    CHECK(guide.offer(stranger, front, now) == Offer::OtherFace && guide.step() == 1);
    CHECK(guide.offer(me, front, now) == Offer::Taken && guide.step() == 2);

    now += 400ms;
    CHECK(assess(faceAt(180, 180, 160, 0.2f)) == State::Turn);
    CHECK(assess(faceAt(180, 180, 160, -0.2f)) == State::Ready);
    CHECK(guide.offer(me, front, now) == Offer::Taken && guide.step() == 3);

    now += 400ms;
    CHECK(assess(faceAt(180, 180, 160, 0.0f, 0.4f)) == State::Ready); // chin up
    CHECK(assess(front) == State::Turn);
    CHECK(guide.offer(me, front, now) == Offer::Taken && guide.step() == 4);

    now += 400ms;
    CHECK(assess(faceAt(180, 180, 160, 0.0f, 0.62f)) == State::Ready); // chin down
    CHECK(assess(front) == State::Turn);
    CHECK(guide.offer(me, front, now) == Offer::Taken && guide.step() == 5);

    now += 400ms;
    CHECK(assess(faceAt(180, 180, 160, 0.15f)) == State::Turn);  // not steep enough yet
    CHECK(assess(faceAt(180, 180, 160, 0.28f)) == State::Ready); // steep left
    now += 4s;
    CHECK(assess(front) == State::Ready); // patience fallback
    CHECK(guide.offer(me, front, now) == Offer::Taken && guide.step() == 6 && !guide.finished());

    // Somebody else took the seat: their face never joins the samples of the first
    for (int i = 0; i < 11; ++i) CHECK(guide.offer(stranger, front, now) == Offer::OtherFace);
    CHECK(guide.offer(stranger, front, now) == Offer::StartedOver && guide.step() == 0);
}

void testFaceAlignmentAndCosine() {
    // Source landmarks shifted by (+50, +30) and scaled by 2.0 relative to canonical 112x112
    const std::array<lumen_id::Point2f, 5> src = {{
        {50.0f + 2.0f * 38.2946f, 30.0f + 2.0f * 51.6963f},
        {50.0f + 2.0f * 73.5318f, 30.0f + 2.0f * 51.5014f},
        {50.0f + 2.0f * 56.0252f, 30.0f + 2.0f * 71.7366f},
        {50.0f + 2.0f * 41.5493f, 30.0f + 2.0f * 92.3655f},
        {50.0f + 2.0f * 70.7299f, 30.0f + 2.0f * 92.2041f},
    }};
    const auto inv = lumen_id::estimateInverseFaceAlignment(src);
    CHECK(inv.valid);
    CHECK(std::fabs(inv.m00 - 2.0f) < 1e-3f);
    CHECK(std::fabs(inv.m11 - 2.0f) < 1e-3f);
    CHECK(std::fabs(inv.tx - 50.0f) < 1e-2f);
    CHECK(std::fabs(inv.ty - 30.0f) < 1e-2f);

    lumen_id::Embedding a{}, b{}, c{};
    a[0] = 3.0f; a[1] = 4.0f;
    b[0] = 6.0f; b[1] = 8.0f;
    c[0] = -4.0f; c[1] = 3.0f;
    lumen_id::l2Normalize(a);
    lumen_id::l2Normalize(b);
    lumen_id::l2Normalize(c);
    CHECK(std::fabs(lumen_id::cosineSimilarity(a, b) - 1.0f) < 1e-5f);
    CHECK(std::fabs(lumen_id::cosineSimilarity(a, c)) < 1e-5f);

    // Landmarks that are no numbers lead nowhere, and not out of the picture
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    const std::vector<uint8_t> picture(64 * 64, 200);
    std::vector<uint8_t> crop(112 * 112, 1);
    for (const float bad : {nan, inf, -inf, 1e30f}) {
        auto wrong = src;
        wrong[2].x = bad;
        const auto map = lumen_id::estimateInverseFaceAlignment(wrong);
        CHECK(!map.valid || std::isfinite(map.tx));
        lumen_id::warpAlignedFace112(picture.data(), 64, 64, {bad, 0, 0, 0, 1, 0, true}, crop.data());
        lumen_id::warpAlignedFace112(picture.data(), 64, 64, {1, 0, bad, 0, 1, bad, true}, crop.data());
        CHECK(crop[5000] == 0);
    }
    lumen_id::Embedding broken{};
    broken.fill(nan);
    CHECK(lumen_id::cosineSimilarity(a, broken) == 0.0f);
}

void testStoreRoundTrip() {
    TempDir dir;
    lumen_id::Store store(dir.path);
    lumen_id::DaemonConfig cfg;
    cfg.enabled = false;
    cfg.autoDismiss = false;
    cfg.threshold = 0.45f;
    cfg.timeoutMs = 5500;
    CHECK(store.saveConfig(cfg));

    const auto loadedCfg = store.loadConfig();
    CHECK(loadedCfg.enabled == false);
    CHECK(loadedCfg.autoDismiss == false);
    CHECK(std::fabs(loadedCfg.threshold - 0.45f) < 1e-4f);
    CHECK(loadedCfg.timeoutMs == 5500);

    lumen_id::FaceProfile prof;
    prof.id = "face-1";
    prof.label = "기본 얼굴";
    prof.createdAt = 1700000000;
    lumen_id::Embedding e{};
    for (size_t i = 0; i < e.size(); ++i) e[i] = float(i + 1) * 0.01f;
    lumen_id::l2Normalize(e);
    prof.embeddings.push_back(e);

    CHECK(store.addProfile("naen", prof));
    const auto profiles = store.loadUserProfiles("naen");
    CHECK(profiles.size() == 1);
    CHECK(profiles[0].id == "face-1");
    CHECK(profiles[0].label == "기본 얼굴");
    CHECK(profiles[0].embeddings.size() == 1);
    CHECK(lumen_id::Store::bestSimilarity(profiles, e) > 0.999f);

    // Multi-angle centroid boost + second profile (glasses) support
    lumen_id::FaceProfile glasses;
    glasses.id = "face-2";
    glasses.label = "안경 쓴 모습";
    glasses.createdAt = 1700000100;
    lumen_id::Embedding g1{}, g2{}, mid{};
    g1[0] = 0.8f; g1[1] = 0.6f;
    g2[0] = 0.8f; g2[1] = -0.6f;
    mid[0] = 1.0f;
    lumen_id::l2Normalize(g1);
    lumen_id::l2Normalize(g2);
    glasses.embeddings = {g1, g2};
    CHECK(store.addProfile("naen", glasses));
    const auto both = store.loadUserProfiles("naen");
    CHECK(both.size() == 2);
    CHECK(lumen_id::Store::bestSimilarity(both, mid) > 0.999f); // centroid of g1+g2 aligns with mid!
    CHECK(store.deleteProfile("naen", "face-2", false));

    CHECK(store.deleteProfile("naen", "face-1", false));
    CHECK(store.loadUserProfiles("naen").empty());
    CHECK(!store.deleteProfile("naen", "face-1", false));
    CHECK(!store.addProfile("../naen", prof) && !store.deleteProfile("../naen", "x", true));

    // For root alone, and nothing is left of writing them
    struct stat info{};
    CHECK(::stat((dir.path + "/users/naen.json").c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
    CHECK(::stat((dir.path + "/users").c_str(), &info) == 0 && (info.st_mode & 0777) == 0700);
    for (const auto &entry : std::filesystem::recursive_directory_iterator(dir.path)) {
        CHECK(entry.path().string().find(".tmp") == std::string::npos);
    }
}

std::string embeddingText(const char *number, int count) {
    std::string text = "[";
    for (int i = 0; i < count; ++i) text += (i ? "," : "") + std::string(number);
    return text + "]";
}

void testDamagedFilesEndSomewhere() {
    TempDir dir;
    const lumen_id::Store store(dir.path);
    const auto facesIn = [&](const std::string &text) {
        dir.write("users/naen.json", text);
        return store.loadUserProfiles("naen").size();
    };
    const auto with = [](const std::string &embedding, const std::string &more = {}) {
        return "{\"version\":1,\"profiles\":[{\"id\":\"a\",\"label\":\"b\"" + more + ",\"embeddings\":[" + embedding + "]}]}";
    };
    const auto good = with(embeddingText("0.1", 128), ",\"new\":{\"x\":[1,{\"y\":null}],\"z\":false}");
    CHECK(facesIn(good) == 1);
    const auto began = Clock::now();
    for (const auto &text : {std::string("{\"x\":[}"), std::string("{\"x\":{]"), std::string("{\"x\":"), std::string("{\"profiles\":[{\"embeddings\":[[abc]]}]}"),
                             std::string("{\"profiles\":[{\"embeddings\":[[1,}"), std::string("{\"profiles\":[1]}"), std::string("[]"), std::string("\0\0", 2),
                             "{\"x\":" + std::string(200000, '['), "{\"x\":" + std::string(200000, '{'), with(embeddingText("nan", 128)), with(embeddingText("0", 128)),
                             with(embeddingText("1e999", 128)), with(embeddingText("0.1", 127)), with(embeddingText("0.1", 129)), with("[1,2"),
                             with(embeddingText("0.1", 128), ",\"createdAt\":1e300")}) {
        CHECK(facesIn(text) == 0);
    }
    // Cut off anywhere, as after a power cut
    for (size_t size = 0; size + 1 < good.size(); size += 7) CHECK(facesIn(good.substr(0, size)) == 0);
    CHECK(Clock::now() - began < 5s);

    // Not through a link, not from a pipe (without waiting for somebody to write), and not without end
    dir.write("elsewhere.json", good);
    const std::string file = dir.path + "/users/naen.json";
    std::filesystem::remove(file);
    std::filesystem::create_symlink(dir.path + "/elsewhere.json", file);
    lumen_id::FaceProfile profile;
    profile.id = "new";
    profile.embeddings.emplace_back().fill(0.1f);
    CHECK(store.loadUserProfiles("naen").empty());
    std::string error;
    CHECK(!store.addProfile("naen", profile, &error) && !error.empty()); // what cannot be read is not replaced
    std::filesystem::remove(file);
    CHECK(::mkfifo(file.c_str(), 0600) == 0);
    CHECK(store.loadUserProfiles("naen").empty());
    std::filesystem::remove(file);
    CHECK(facesIn(good + std::string(5 << 20, ' ')) == 0);
    CHECK(facesIn("{") == 0);
    CHECK(store.addProfile("naen", profile) && store.loadUserProfiles("naen").size() == 1); // but what is damaged is

    for (const char *text : {"{\"threshold\":nan,\"timeoutMs\":1e300,\"requiredMatches\":-1e300}", "{\"threshold\":", "[1]"}) {
        dir.write("config.json", text);
        const auto cfg = store.loadConfig();
        CHECK(cfg.threshold >= 0.20f && cfg.threshold <= 0.90f);
        CHECK(cfg.timeoutMs >= 1500 && cfg.timeoutMs <= 30000 && cfg.requiredMatches >= 1);
    }
    std::filesystem::remove(dir.path + "/config.json");
    CHECK(store.loadConfig().enabled);
    std::filesystem::create_directory(dir.path + "/config.json");
    CHECK(!store.loadConfig().enabled); // it may say that it is off
}

void testWritersDoNotMix() {
    TempDir dir;
    const lumen_id::Store store(dir.path);
    std::vector<std::thread> writers;
    for (int i = 0; i < 4; ++i) {
        writers.emplace_back([&store, i] {
            lumen_id::FaceProfile profile;
            profile.embeddings.assign(size_t(1 + i * 3), {});
            for (auto &embedding : profile.embeddings) embedding.fill(0.1f);
            for (int round = 0; round < 10; ++round) {
                profile.id = std::to_string(i);
                if (!store.saveUserProfiles("naen", {profile})) std::abort();
            }
        });
    }
    for (int i = 0; i < 100; ++i) { // the one or the other, and never both
        const auto faces = store.loadUserProfiles("naen");
        if (faces.empty()) continue; // before the first
        CHECK(faces.size() == 1 && faces[0].embeddings.size() == size_t(1 + std::stoi(faces[0].id) * 3));
    }
    for (auto &writer : writers) writer.join();
    CHECK(store.loadUserProfiles("naen").size() == 1);
}

void testOnnxModelsLoadIfPresent() {
    const std::string yunet = "/home/naen/.cache/lumen-id-models/face_detection_yunet_2023mar.onnx";
    const std::string sface = "/home/naen/.cache/lumen-id-models/face_recognition_sface_2021dec.onnx";
    if (!std::filesystem::is_regular_file(yunet) || !std::filesystem::is_regular_file(sface)) {
        return;
    }
    lumen_id::FaceEngine engine;
    lumen_id::FaceEngine::Config cfg;
    cfg.yunetModelPath = yunet;
    cfg.sfaceModelPath = sface;
    std::string err;
    CHECK(engine.load(cfg, &err));
    CHECK(engine.isLoaded());

    // Blank frame should not detect a face
    std::vector<uint8_t> blank(360 * 360, 0);
    lumen_id::FaceEngine::DetectStats stats;
    CHECK(!engine.detectFace(blank.data(), 360, 360, &stats).has_value());
    // The model has to run at all. It takes one input size only, and every other one used to fail as "no face".
    CHECK(stats.error.empty());
    CHECK(stats.maxScore > 0.0f && stats.maxScore < 0.5f);
    // Whatever the shape of the camera's picture
    std::vector<uint8_t> wide(640 * 360, 40);
    CHECK(!engine.detectFace(wide.data(), 640, 360, &stats).has_value() && stats.error.empty());

    lumen_id::FaceEngine broken;
    auto wrong = cfg;
    wrong.yunetModelPath = sface; // loads, but cannot do the job
    CHECK(!broken.load(wrong, &err) && !err.empty() && !broken.isLoaded());

    // Extract embedding from a synthetic landmark box should succeed and yield unit-norm 128-d vector
    std::vector<uint8_t> pattern(360 * 360, 128);
    lumen_id::DetectedFace fakeFace;
    fakeFace.x = 100; fakeFace.y = 80; fakeFace.width = 160; fakeFace.height = 180; fakeFace.score = 0.99f;
    fakeFace.landmarks = {{{145, 140}, {215, 140}, {180, 175}, {152, 210}, {208, 210}}};
    auto emb = engine.extractEmbedding(pattern.data(), 360, 360, fakeFace);
    CHECK(emb.has_value());
    if (emb) {
        CHECK(std::fabs(lumen_id::cosineSimilarity(*emb, *emb) - 1.0f) < 1e-4f);
    }
}

void testPamModuleAgainstMockSocket() {
    const std::string pamSo = PAM_LUMEN_ID_PATH;
    CHECK(std::filesystem::is_regular_file(pamSo));
    TempDir dir;
    const auto &tmpDir = dir.path;

    const std::string sockPath = tmpDir + "/lumen-id.sock";
    const std::string pamConfDir = tmpDir + "/pam.d";
    std::filesystem::create_directories(pamConfDir);

    // PAM config: sufficient pam_lumen_id.so + deny fallback so we can distinguish PAM_SUCCESS vs PAM_IGNORE
    {
        FILE *f = std::fopen((pamConfDir + "/lumen-test").c_str(), "w");
        CHECK(f != nullptr);
        std::fprintf(f, "auth sufficient %s socket=%s\nauth required pam_deny.so\n", pamSo.c_str(), sockPath.c_str());
        std::fclose(f);
    }

    auto runPam = [&]() -> int {
        pam_conv conv{[](int, const pam_message **, pam_response **, void *) { return PAM_CONV_ERR; }, nullptr};
        pam_handle_t *pamh = nullptr;
        int rc = pam_start_confdir("lumen-test", "naen", &conv, pamConfDir.c_str(), &pamh);
        if (rc != PAM_SUCCESS) return rc;
        rc = pam_authenticate(pamh, 0);
        pam_end(pamh, rc);
        return rc;
    };

    // 1. Missing socket -> pam_lumen_id returns PAM_IGNORE -> falls through to pam_deny -> PAM_AUTH_ERR
    CHECK(runPam() == PAM_AUTH_ERR);

    // 2. Mock socket returning ok:true once, then ok:false
    const int lfd = listenAt(sockPath, 4);
    std::thread server([lfd] {
        for (int i = 0; i < 2; ++i) {
            int cfd = ::accept(lfd, nullptr, nullptr);
            if (cfd < 0) break;
            std::string buf;
            auto req = lumen_id::readJsonLine(cfd, buf, 1000);
            if (req && lumen_id::jsonGetString(*req, "cmd") == "consume_approval" && i == 0) {
                lumen_id::writeJsonLine(cfd, "{\"ok\":true,\"score\":0.75}");
            } else {
                lumen_id::writeJsonLine(cfd, "{\"ok\":false}");
            }
            ::close(cfd);
        }
        ::close(lfd);
    });

    CHECK(runPam() == PAM_SUCCESS);  // Approved!
    CHECK(runPam() == PAM_AUTH_ERR); // Single-use consumed -> PAM_IGNORE -> pam_deny!
    server.join();

    // 3. Whatever else comes back is no approval, and nobody waits long for it
    for (const std::string answer : {"", "\n", "ok\n", "true\n", "{\"ok\":truest}\n", "{\"ok\":\"true\"}\n", "{\"ok\":true}", "{\"ok\":true\n",
                                     "{\"error\":\"\\\"ok\\\":true\"}\n", "[{\"ok\":true}]\n", "silence", "endless"}) {
        std::filesystem::remove(sockPath);
        const int listener = listenAt(sockPath, 4);
        std::atomic<bool> over = false;
        std::thread odd([&] {
            const int fd = ::accept(listener, nullptr, nullptr);
            if (answer == "endless") {
                const std::string much(1000, '{');
                while (!over && ::send(fd, much.data(), much.size(), MSG_NOSIGNAL) > 0) {}
            } else if (answer != "silence") {
                [[maybe_unused]] const auto sent = ::send(fd, answer.data(), answer.size(), MSG_NOSIGNAL);
            } else {
                while (!over) std::this_thread::sleep_for(5ms);
            }
            ::close(fd);
        });
        const auto began = Clock::now();
        CHECK(runPam() == PAM_AUTH_ERR);
        CHECK(Clock::now() - began < 1200ms);
        over = true;
        odd.join();
        ::close(listener);
    }

    // 4. A daemon that hangs, with its queue full
    std::filesystem::remove(sockPath);
    const int stuck = listenAt(sockPath, 0);
    std::vector<int> queue;
    for (int fd; queue.size() < 8 && (fd = lumen_id::connectUnixSocket(sockPath, 20)) >= 0;) queue.push_back(fd);
    const auto began = Clock::now();
    CHECK(runPam() == PAM_AUTH_ERR);
    CHECK(Clock::now() - began < 1200ms);
    for (const int fd : queue) ::close(fd);
    ::close(stuck);
}

// The real daemon on a socket and a directory of its own. Nobody is enrolled there, so it never opens a camera.
struct Daemon {
    TempDir dir;
    std::string socket = dir.path + "/run/lumen-id.sock";
    pid_t pid = -1;

    explicit Daemon(const char *idleExit) {
        pid = ::fork();
        if (pid == 0) {
            const std::string data = dir.path + "/data";
            ::execl(LUMEN_IDD_PATH, LUMEN_IDD_PATH, "--socket", socket.c_str(), "--data-dir", data.c_str(), "--idle-exit", idleExit, nullptr);
            ::_exit(127);
        }
        for (int i = 0; i < 500 && ::access(socket.c_str(), F_OK) != 0; ++i) std::this_thread::sleep_for(10ms);
    }
    ~Daemon() {
        if (pid > 0) ::kill(pid, SIGKILL), ::waitpid(pid, nullptr, 0);
    }
    // Its exit status, or -1 when it does not end
    int end(std::chrono::milliseconds limit) {
        int status = 0;
        for (const auto until = Clock::now() + limit; Clock::now() < until; std::this_thread::sleep_for(10ms)) {
            if (::waitpid(pid, &status, WNOHANG) != pid) continue;
            pid = -1;
            return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        }
        return -1;
    }
    int connect() const { return lumen_id::connectUnixSocket(socket, 2000); }
    std::string ask(const std::string &request, int timeoutMs = 3000) const {
        const int fd = connect();
        std::string buffer;
        if (!request.empty() && ::send(fd, request.data(), request.size(), MSG_NOSIGNAL) < 0) buffer.clear();
        const auto answer = lumen_id::readJsonLine(fd, buffer, timeoutMs);
        ::close(fd);
        return answer.value_or("");
    }
};

void testDaemonWithstandsItsClients() {
    Daemon daemon("0");
    const std::string ping = "{\"cmd\":\"cancel\"}\n", fine = "{\"ok\":true}";
    CHECK(daemon.ask(ping) == fine);
    struct stat info{};
    CHECK(::stat(daemon.socket.c_str(), &info) == 0 && (info.st_mode & 0777) == 0666);

    for (const std::string odd : {"\n", "{\n", "[]\n", "{\"cmd\":1}\n", "{\"cmd\":\"nothing\"}\n"}) CHECK(daemon.ask(odd).find("\"ok\":false") != std::string::npos);
    CHECK(daemon.ask(std::string(100000, '{')).empty()); // without an end
    if (::geteuid() != 0) {
        for (const char *cmd : {"consume_approval", "delete", "set_enabled", "set_auto_dismiss", "enroll"}) {
            CHECK(daemon.ask("{\"cmd\":\"" + std::string(cmd) + "\",\"user\":\"root\",\"enabled\":true}\n").find("root_required") != std::string::npos);
        }
        for (const char *cmd : {"verify", "cancel", "status"}) {
            CHECK(daemon.ask("{\"cmd\":\"" + std::string(cmd) + "\",\"user\":\"root\"}\n").find("permission_denied") != std::string::npos);
            CHECK(daemon.ask("{\"cmd\":\"" + std::string(cmd) + "\",\"user\":\"../root\"}\n").find("permission_denied") != std::string::npos);
        }
        // Somebody who takes all they can get, and says nothing
        std::vector<int> idle;
        for (int i = 0; i < 40; ++i) idle.push_back(daemon.connect());
        CHECK(daemon.ask(ping).find("busy") != std::string::npos);
        int threads = 0;
        for ([[maybe_unused]] const auto &task : std::filesystem::directory_iterator("/proc/" + std::to_string(daemon.pid) + "/task")) ++threads;
        CHECK(threads <= 12); // 8 and the main one, and what a sanitizer has of its own
        std::this_thread::sleep_for(2300ms); // they had their time
        CHECK(daemon.ask(ping) == fine);
        for (const int fd : idle) ::close(fd);
    }
    // Gone before the answer
    for (int i = 0; i < 20; ++i) {
        const int fd = daemon.connect();
        [[maybe_unused]] const auto sent = ::send(fd, ping.data(), ping.size(), MSG_NOSIGNAL);
        ::close(fd);
    }
    const int silent = daemon.connect();
    std::this_thread::sleep_for(50ms);
    ::kill(daemon.pid, SIGTERM); // with somebody still there
    CHECK(daemon.end(5s) == 0);
    CHECK(::access(daemon.socket.c_str(), F_OK) != 0);
    ::close(silent);
}

void testDaemonEndsWhenIdle() {
    Daemon daemon("1");
    CHECK(daemon.ask("{\"cmd\":\"cancel\"}\n") == "{\"ok\":true}");
    const auto began = Clock::now();
    CHECK(daemon.end(5s) == 0);
    CHECK(Clock::now() - began > 700ms);
    CHECK(::access(daemon.socket.c_str(), F_OK) != 0);
}

} // namespace

int main() {
    testProtocolJson();
    testMalformedJsonSaysNothing();
    testSocketsKeepTheirTime();
    testCameraNames();
    testStrobeFilterAndNormalization();
    testToneMappingLiftsFaceUnderSpecularPeaks();
    testBase64();
    testEnrollGuide();
    testFaceAlignmentAndCosine();
    testStoreRoundTrip();
    testDamagedFilesEndSomewhere();
    testWritersDoNotMix();
    testOnnxModelsLoadIfPresent();
    testPamModuleAgainstMockSocket();
    testDaemonWithstandsItsClients();
    testDaemonEndsWhenIdle();
    std::printf("lumen-id-tests: %d/%d checks passed\n", gChecks - gFailed, gChecks);
    return gFailed == 0 ? 0 : 1;
}
