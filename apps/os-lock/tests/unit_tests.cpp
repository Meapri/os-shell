// Everything that needs no compositor. PAM runs for real, but only with configurations in a scratch
// directory: the system's would count failures against the account of whoever runs this.
#include "../../../services/tests/check.hpp"

#include "clock_shape.hpp"
#include "clock_view.hpp"
#include "greetd_auth.hpp"
#include "lock_screen_controller.hpp"
#include "lumen_id_pill.hpp"
#include "media_card.hpp"
#include "minute_clock.hpp"
#include "os_services/json.hpp"
#include "os_shell/core/wallpaper_panel.hpp"
#include "password_input.hpp"
#include "silk_wallpaper_view.hpp"
#include "view_helpers.hpp"

#include "Scene/ImageContent.h"
#include "UiUi/VisualEffects/GlassEffect.h"

#include <cairo.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>

using namespace os_lock;
using namespace std::chrono_literals;
using uiui::wayland::EventLoop;
using uiui::wayland::KeyInput;
using Clock = std::chrono::steady_clock;
using Effect = PasswordInput::Effect;
using Outcome = AuthResult::Outcome;

namespace {

KeyInput press(uint32_t keysym, std::string text = {}, uint32_t modifiers = 0) {
    KeyInput key;
    key.keysym = keysym;
    key.text = std::move(text);
    key.pressed = true;
    key.modifiers = modifiers;
    return key;
}
KeyInput release(uint32_t keysym, uint32_t modifiers = 0) {
    auto key = press(keysym, {}, modifiers);
    key.pressed = false;
    return key;
}
KeyInput letter(char c, uint32_t modifiers = 0) { return press(uint32_t(c), std::string(1, c), modifiers); }

Secret secretOf(std::string_view text) {
    Secret secret;
    secret.append(text);
    return secret;
}

bool runUntil(EventLoop &loop, const std::function<bool()> &done, std::chrono::milliseconds limit = 3000ms) {
    const auto end = Clock::now() + limit;
    while (!done() && Clock::now() < end) loop.iterate(10ms);
    return done();
}

int threads() {
    int count = 0;
    for ([[maybe_unused]] const auto &task : std::filesystem::directory_iterator("/proc/self/task")) ++count;
    return count;
}

// A PAM configuration whose password is "opensesame"
struct PamDirectory {
    check::TempDir directory;
    PamDirectory() {
        const auto script = directory.write("check.sh", "#!/bin/sh\n[ \"$(tr -d '\\0')\" = opensesame ]\n", true);
        // pam_exec itself would call a failure a system error
        password = "auth [success=1 default=ignore] pam_exec.so expose_authtok quiet " + script +
            "\nauth requisite pam_deny.so\nauth required pam_permit.so\n";
        directory.write("other", "auth required pam_deny.so\naccount required pam_deny.so\n");
    }
    std::string password;
    PamAuthBackend backend(const std::string &service = "hyprlock") const {
        PamAuthBackend::Options options;
        options.service = service;
        options.configDirectory = directory.path;
        return PamAuthBackend(options);
    }
};

// How often the bytes that `hidden` holds, each xor 0x55, are in this process's private writable memory
int copiesInMemory(const std::vector<unsigned char> &hidden) {
    // Shared, so that the search does not find its own buffer
    constexpr size_t kWindow = 1 << 20;
    auto *window = static_cast<unsigned char *>(mmap(nullptr, kWindow, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0));
    const int memory = open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
    std::ifstream maps("/proc/self/maps");
    int copies = 0;
    for (std::string line; std::getline(maps, line);) {
        unsigned long from = 0, to = 0;
        char access[5] = {};
        if (std::sscanf(line.c_str(), "%lx-%lx %4s", &from, &to, access) != 3 || std::strcmp(access, "rw-p") != 0) continue;
        while (from + hidden.size() <= to) {
            const ssize_t size = pread(memory, window, std::min(kWindow, to - from), off_t(from));
            if (size < ssize_t(hidden.size())) break; // unmapped since
            for (size_t at = 0; at + hidden.size() <= size_t(size); ++at) {
                copies += std::equal(hidden.begin(), hidden.end(), window + at, [](int a, int b) { return (b ^ 0x55) == a; });
            }
            from += size_t(size) - (hidden.size() - 1);
        }
    }
    close(memory);
    munmap(window, kWindow);
    return copies;
}

struct Screen {
    EventLoop loop;
    MockAuthBackend *mock = nullptr;
    int unlocked = 0;
    std::vector<PowerAction> power;
    std::shared_ptr<LockScreenController> controller;

    explicit Screen(MockAuthBackend::Options options = {}) {
        auto backend = std::make_unique<MockAuthBackend>(std::move(options));
        mock = backend.get();
        LockScreenOptions lock;
        lock.auth = std::move(backend);
        lock.onUnlocked = [this] { ++unlocked; };
        lock.onPower = [this](PowerAction action) { power.push_back(action); };
        lock.capsLock = false;
        controller = LockScreenController::create(loop, std::move(lock));
    }
    void type(std::string_view text) {
        for (const char c : text) {
            controller->handleKey(letter(c));
            controller->handleKey(release(uint32_t(c)));
        }
    }
    void enter() { controller->handleKey(press(XKB_KEY_Return)); }
    LockScreenController::State state() const { return controller->state(); }
    bool settle() {
        return runUntil(loop, [this] { return !state().checking; });
    }
};

} // namespace

// ---- Password buffer ----

TEST(secret_edits_whole_characters) {
    Secret secret;
    CHECK(secret.empty());
    CHECK(!secret.removeLastCharacter());
    CHECK(secret.append("a한"));
    CHECK(secret.append("é😀"));
    CHECK_EQ(secret.characters(), size_t(4));
    CHECK(secret.removeLastCharacter());
    CHECK_EQ(std::string(secret.view()), "a한é");
    secret.removeLastCharacter();
    secret.removeLastCharacter();
    CHECK_EQ(std::string(secret.c_str()), "a");
}

TEST(secret_is_bounded) {
    Secret secret;
    CHECK(secret.append(std::string(Secret::kMaxBytes - 1, 'x')));
    CHECK(!secret.append("한")); // not half of it
    CHECK_EQ(secret.characters(), Secret::kMaxBytes - 1);
    CHECK(secret.append("y"));
    CHECK(!secret.append("z"));
    CHECK(!Secret().append(std::string_view("a\0b", 3)));
}

TEST(secret_leaves_only_zeros) {
    Secret secret = secretOf("correct horse");
    const char *page = secret.c_str();
    const auto zeros = [&](size_t from) { return std::all_of(page + from, page + 4096, [](char c) { return c == 0; }); };
    secret.removeLastCharacter();
    CHECK(zeros(12));
    CHECK(!zeros(0));
    secret.clear();
    CHECK(zeros(0));
    CHECK(secret.empty());

    // Moving hands the page over instead of copying it
    secret.append("again");
    Secret other = std::move(secret);
    CHECK_EQ(static_cast<const void *>(other.c_str()), static_cast<const void *>(page));
    CHECK(secret.empty());
    CHECK_EQ(std::string(secret.c_str()), "");
    CHECK(secret.append("new"));
}

TEST(destroyed_secret_unmaps_its_page) {
    const char *page = nullptr;
    {
        const Secret secret = secretOf("gone");
        page = secret.c_str();
    }
    unsigned char resident;
    CHECK(mincore(const_cast<char *>(page), 1, &resident) != 0 && errno == ENOMEM);
}

TEST(secret_stays_out_of_child_processes) {
    const Secret secret = secretOf("hunter2");
    const pid_t child = fork();
    if (child == 0) _exit(std::ranges::all_of(std::string_view(secret.c_str(), 64), [](char byte) { return byte == 0; }) ? 0 : 1);
    int status = -1;
    REQUIRE(waitpid(child, &status, 0) == child);
    CHECK_EQ(status, 0);
    CHECK_EQ(std::string(secret.view()), "hunter2");
}

// ---- Keys ----

TEST(keys_edit_the_password) {
    PasswordInput input;
    CHECK(input.handle(letter('p')) == Effect::Inserted);
    CHECK(input.handle(release('p')) == Effect::None);
    CHECK(input.handle(press(XKB_KEY_P, "P", uiui::wayland::ModifierShift)) == Effect::Inserted);
    CHECK(input.handle(press(0x1000000 + 0xD55C, "한")) == Effect::Inserted);
    CHECK_EQ(std::string(input.secret().view()), "pP한");
    CHECK(input.handle(press(XKB_KEY_BackSpace)) == Effect::Removed);
    CHECK_EQ(std::string(input.secret().view()), "pP");
    CHECK(input.handle(press(XKB_KEY_Return)) == Effect::Submit);
    CHECK(input.handle(press(XKB_KEY_KP_Enter)) == Effect::Submit);
    auto held = press(XKB_KEY_Return);
    held.repeats = true;
    CHECK(input.handle(held) == Effect::None);
}

TEST(escape_and_control_u_clear) {
    PasswordInput input;
    input.handle(letter('a'));
    CHECK(input.handle(press(XKB_KEY_Escape)) == Effect::Cleared);
    CHECK(input.secret().empty());
    CHECK(input.handle(press(XKB_KEY_Escape)) == Effect::None);
    CHECK(input.handle(press(XKB_KEY_BackSpace)) == Effect::None);
    input.handle(letter('b'));
    CHECK(input.handle(letter('u', uiui::wayland::ModifierControl)) == Effect::Cleared);
    CHECK(input.handle(letter('u')) == Effect::Inserted);
    CHECK_EQ(std::string(input.secret().view()), "u");
}

TEST(shortcuts_type_nothing) {
    PasswordInput input;
    for (const auto modifier : {uiui::wayland::ModifierControl, uiui::wayland::ModifierAlt, uiui::wayland::ModifierLogo}) {
        CHECK(input.handle(letter('c', modifier)) == Effect::None);
    }
    CHECK(input.handle(press(XKB_KEY_Shift_L)) == Effect::None);
    CHECK(input.secret().empty());
}

TEST(caps_lock_follows_every_key) {
    constexpr uint32_t kCaps = uiui::wayland::ModifierCapsLock;
    PasswordInput input;
    // The key that switches it on still carries the old state, and so does its release when it goes off.
    input.handle(press(XKB_KEY_Caps_Lock));
    CHECK(input.capsLock());
    input.handle(release(XKB_KEY_Caps_Lock, kCaps));
    CHECK(input.capsLock());
    input.handle(press(XKB_KEY_A, "A", kCaps));
    CHECK(input.capsLock());
    input.handle(press(XKB_KEY_Caps_Lock, {}, kCaps));
    CHECK(!input.capsLock());
    input.handle(release(XKB_KEY_Caps_Lock, kCaps));
    CHECK(!input.capsLock());
    // Switched on elsewhere
    input.handle(release(XKB_KEY_a, kCaps));
    CHECK(input.capsLock());
    CHECK_EQ(std::string(input.secret().view()), "A");
}

TEST(caps_lock_is_known_from_the_start) {
    check::TempDir leds;
    leds.write("input2::numlock/brightness", "1\n");
    leds.write("input2::capslock/brightness", "0\n");
    CHECK(!capsLockFromLeds(leds.path.c_str()));
    leds.write("input9::capslock/brightness", "1\n");
    CHECK(capsLockFromLeds(leds.path.c_str()));
    CHECK(!capsLockFromLeds("/nonexistent"));
}

// ---- Authentication ----

TEST(answers_arrive_on_the_loop) {
    EventLoop loop;
    auto backend = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{.password = "right", .delay = 120ms});
    PamAuthenticator auth(loop, std::move(backend));
    const int before = threads();
    std::optional<AuthResult> result;
    std::thread::id thread;
    const auto start = Clock::now();
    CHECK(auth.authenticate(secretOf("right"), [&](const AuthResult &r) { result = r, thread = std::this_thread::get_id(); }));
    CHECK(Clock::now() - start < 60ms); // the loop goes on
    CHECK(auth.isBusy());
    CHECK(!auth.authenticate(secretOf("right"), [](const AuthResult &) {}));
    CHECK_EQ(threads(), before + 1);
    REQUIRE(runUntil(loop, [&] { return result.has_value(); }));
    CHECK(result->ok());
    CHECK(thread == std::this_thread::get_id());
    CHECK(!auth.isBusy());

    // The same worker takes the next one, and nothing wakes the loop in between
    const auto wakeups = loop.stats().wakeups;
    loop.iterate(200ms);
    CHECK(loop.stats().wakeups <= wakeups + 1); // the end of our own limit
    result.reset();
    auth.authenticate(secretOf("wrong"), [&](const AuthResult &r) { result = r; });
    REQUIRE(runUntil(loop, [&] { return result.has_value(); }));
    CHECK(result->outcome == Outcome::Denied);
    CHECK_EQ(threads(), before + 1);
}

TEST(without_a_thread_there_is_an_answer) {
    if (geteuid() == 0) return; // root has no such limit
    EventLoop loop;
    PamAuthenticator auth(loop, std::make_unique<MockAuthBackend>(MockAuthBackend::Options{.password = "right"}));
    std::optional<AuthResult> result;
    const auto take = [&](const AuthResult &r) { result = r; };
    rlimit before{};
    REQUIRE(getrlimit(RLIMIT_NPROC, &before) == 0);
    const rlimit none{1, before.rlim_max};
    REQUIRE(setrlimit(RLIMIT_NPROC, &none) == 0);
    for (const bool face : {false, true}) {
        result.reset();
        CHECK(face ? auth.authenticateBiometric(take) : auth.authenticate(secretOf("right"), take));
        CHECK(!result); // on the loop, as always
        runUntil(loop, [&] { return result.has_value(); });
        CHECK(result && result->outcome == Outcome::Unavailable && !result->message.empty());
        CHECK(!auth.isBusy());
    }
    setrlimit(RLIMIT_NPROC, &before);
    sigset_t blocked;
    pthread_sigmask(SIG_SETMASK, nullptr, &blocked);
    CHECK(!sigismember(&blocked, SIGTERM));
    // And the next attempt finds one
    result.reset();
    CHECK(auth.authenticate(secretOf("right"), take));
    REQUIRE(runUntil(loop, [&] { return result.has_value(); }));
    CHECK(result->ok());
}

TEST(mock_denies_first) {
    MockAuthBackend mock({.password = "x", .failures = 2, .deniedMessage = "no"});
    CHECK_EQ(mock.authenticate(secretOf("x")).message, "no");
    CHECK(!mock.authenticate(secretOf("x")).ok());
    CHECK(mock.authenticate(secretOf("x")).ok());
    CHECK_EQ(mock.attempts(), 3);
}

TEST(leaving_does_not_wait_for_pam) {
    EventLoop loop;
    bool called = false;
    const auto start = Clock::now();
    {
        PamAuthenticator auth(loop, std::make_unique<MockAuthBackend>(MockAuthBackend::Options{.delay = 700ms}));
        auth.authenticate(secretOf("x"), [&](const AuthResult &) { called = true; });
        std::this_thread::sleep_for(50ms);
    }
    CHECK(Clock::now() - start < 400ms);
    std::this_thread::sleep_for(800ms); // the worker ends by itself
    loop.iterate(1ms);
    CHECK(!called);
    CHECK_EQ(threads(), 1);
}

TEST(a_failing_backend_does_not_unlock) {
    struct Broken final : AuthBackend {
        AuthResult authenticate(Secret) override { throw std::runtime_error("broken"); }
    };
    EventLoop loop;
    PamAuthenticator auth(loop, std::make_unique<Broken>());
    std::optional<AuthResult> result;
    auth.authenticate(secretOf("x"), [&](const AuthResult &r) { result = r; });
    REQUIRE(runUntil(loop, [&] { return result.has_value(); }));
    CHECK(result->outcome == Outcome::Unavailable);
    CHECK_EQ(result->message, "broken");
}

TEST(pam_checks_the_password) {
    PamDirectory pam;
    pam.directory.write("hyprlock", pam.password + "account required pam_permit.so\n");
    auto backend = pam.backend();
    CHECK_EQ(backend.service(), "hyprlock");
    CHECK_EQ(backend.accountService(), "hyprlock");
    CHECK(backend.authenticate(secretOf("opensesame")).ok());
    CHECK(backend.authenticate(secretOf("opensesam")).outcome == Outcome::Denied);
    CHECK(backend.authenticate(Secret()).outcome == Outcome::Denied);
}

TEST(pam_service_without_account_rules) {
    // What Hyprlock installs. PAM itself would apply the account rules of "other" and refuse everyone.
    PamDirectory pam;
    pam.directory.write("hyprlock", "# a comment\nauth include login\n");
    pam.directory.write("login", pam.password + "account required pam_permit.so\n");
    auto backend = pam.backend();
    CHECK_EQ(backend.service(), "hyprlock");
    CHECK_EQ(backend.accountService(), "login");
    CHECK(backend.authenticate(secretOf("opensesame")).ok());
    CHECK(!backend.authenticate(secretOf("wrong")).ok());
}

TEST(pam_falls_back_to_login) {
    PamDirectory pam;
    pam.directory.write("login", pam.password + "account required pam_permit.so\n");
    auto backend = pam.backend();
    CHECK_EQ(backend.service(), "login");
    CHECK(backend.authenticate(secretOf("opensesame")).ok());
    CHECK(!backend.authenticate(secretOf("wrong")).ok());
}

TEST(pam_account_rules_count) {
    PamDirectory pam;
    pam.directory.write("hyprlock", pam.password + "account required pam_deny.so\n");
    CHECK(!pam.backend().authenticate(secretOf("opensesame")).ok());
    PamDirectory nothing; // only "other"
    CHECK(!nothing.backend().authenticate(secretOf("opensesame")).ok());
}

TEST(pam_messages_are_passed_on) {
    PamDirectory pam;
    pam.directory.write("notice", "잠시 잠겼습니다");
    pam.directory.write("hyprlock", "auth required pam_echo.so file=" + pam.directory.path + "/notice\nauth required pam_deny.so\n");
    const auto result = pam.backend().authenticate(secretOf("x"));
    CHECK(result.outcome == Outcome::Denied);
    CHECK(result.message.find("잠시 잠겼습니다") != std::string::npos);
}

TEST(no_password_stays_in_memory) {
    PamDirectory pam;
    pam.directory.write("hyprlock", pam.password + "account required pam_permit.so\n");
    // Never in the clear outside of the Secret
    std::vector<unsigned char> hidden;
    for (int index = 0; index < 24; ++index) hidden.push_back(static_cast<unsigned char>(('a' + index * 7 % 26) ^ 0x55));
    EventLoop loop;
    PamAuthenticator auth(loop, std::make_unique<PamAuthBackend>(pam.backend()));
    Secret secret;
    for (const auto byte : hidden) {
        const char c = char(byte ^ 0x55);
        secret.append({&c, 1});
    }
    CHECK_EQ(copiesInMemory(hidden), 1); // the search works
    std::optional<AuthResult> result;
    auth.authenticate(std::move(secret), [&](const AuthResult &r) { result = r; });
    REQUIRE(runUntil(loop, [&] { return result.has_value(); }));
    CHECK(result->outcome == Outcome::Denied);
    CHECK_EQ(copiesInMemory(hidden), 0);
}

// ---- Clock ----

TEST(glass_tint_is_a_plain_number_from_0_to_1) {
    CHECK_EQ(parseGlassTint("0.00\n"), 0.0);
    CHECK_EQ(parseGlassTint("  0.35 \n"), 0.35);
    CHECK_EQ(parseGlassTint("1"), 1.0);
    CHECK_EQ(parseGlassTint("1.5"), 1.0);
    CHECK_EQ(parseGlassTint("-3"), 0.0);
    for (const auto *text : {"", "\n", "half", "0,7", "0.7 0.8", "nan", "inf", "1e-1", "0x1"}) CHECK_EQ(parseGlassTint(text), 0.5);
}

TEST(korean_date_and_time) {
    std::tm time{};
    time.tm_mon = 11, time.tm_mday = 30, time.tm_wday = 3, time.tm_hour = 9, time.tm_min = 5;
    CHECK_EQ(koreanDate(time), "12월 30일 수요일");
    CHECK_EQ(clockText(time), "09:05");
    time.tm_hour = 14, time.tm_min = 36;
    CHECK_EQ(clockText(time), "14:36");
    time.tm_mon = 0, time.tm_mday = 3, time.tm_wday = 0, time.tm_hour = 0, time.tm_min = 0;
    CHECK_EQ(koreanDate(time), "1월 3일 일요일");
    CHECK_EQ(clockText(time), "00:00");
}

TEST(minutes_begin_on_the_minute) {
    CHECK_EQ(nextMinute(1'800'000'000), std::time_t(1'800'000'060));
    CHECK_EQ(nextMinute(1'800'000'001), std::time_t(1'800'000'060));
    CHECK_EQ(nextMinute(1'800'000'059), std::time_t(1'800'000'060));
}

TEST(clock_sleeps_until_the_next_minute) {
    EventLoop loop;
    int changes = 0;
    const MinuteClock clock(loop, [&] { ++changes; });
    // What the kernel has: one timer on the wall clock, without an interval
    int found = 0;
    for (const auto &entry : std::filesystem::directory_iterator("/proc/self/fdinfo")) {
        std::ifstream file(entry.path());
        std::stringstream text;
        text << file.rdbuf();
        const auto info = text.str();
        const auto at = info.find("it_value: (");
        if (at == info.npos || info.find("clockid: 0") == info.npos) continue;
        ++found;
        timespec now{};
        clock_gettime(CLOCK_REALTIME, &now);
        const double left = std::stod(info.substr(at + 11)) + std::stod(info.substr(info.find(',', at) + 1)) / 1e9;
        const double due = std::fmod(double(now.tv_sec % 60) + double(now.tv_nsec) / 1e9 + left, 60);
        CHECK(left > 0 && left <= 60);
        CHECK(due < 0.05 || due > 59.95);
        CHECK(info.find("it_interval: (0, 0)") != info.npos);
    }
    CHECK_EQ(found, 1);
    CHECK_EQ(changes, 0);
}

TEST(digits_are_spaced_by_eye) {
    const auto ones = clockShape("11:11"), eights = clockShape("08:48");
    CHECK(ones.width < .75 * eights.width); // no holes around a 1
    CHECK_EQ(ones.height, eights.height);
    CHECK_EQ(ones.stroke, eights.stroke);
    CHECK(eights.width > 200 && eights.height > 70);
    CHECK(clockShape("08:48").pieces == eights.pieces);
    CHECK(eights.pieces.size() > ones.pieces.size());
    for (const auto *time : {"00:00", "08:48", "20:38", "23:59", "19:46", "17:07"}) {
        const auto shape = clockShape(time);
        CHECK(shape.pieces.size() < 320); // the glass goes through all of them for every pixel of its shape
        for (const auto &piece : shape.pieces) {
            CHECK(piece.x - piece.reachX() > 0 && piece.x + piece.reachX() < shape.width);
            CHECK(piece.y - piece.reachY() > 0 && piece.y + piece.reachY() < shape.height);
        }
    }
    // The dots of the colon stand evenly above and below the middle
    const auto colon = clockShape(":");
    CHECK_EQ(colon.pieces.size(), size_t(2));
    CHECK(std::abs(colon.pieces[0].y + colon.pieces[1].y - colon.height) < .01);
}

TEST(digits_come_in_rounds_that_do_not_touch) {
    const auto pieces = clockShape("08:48").pieces;
    const auto ordered = inRounds(pieces, 40);
    CHECK_EQ(ordered.size(), pieces.size());
    for (const auto &piece : pieces) CHECK(std::ranges::count(ordered, piece) == std::ranges::count(pieces, piece));
    int rounds = 1;
    size_t start = 0;
    for (size_t at = 0; at < ordered.size(); ++at) {
        const auto &a = ordered[at];
        const bool touches = std::any_of(ordered.begin() + long(start), ordered.begin() + long(at), [&](const ClockPiece &b) {
            return std::abs(a.x - b.x) < a.reachX() + b.reachX() + 40 && std::abs(a.y - b.y) < a.reachY() + b.reachY() + 40;
        });
        if (touches) ++rounds, start = at;
    }
    CHECK(rounds * 3 < int(pieces.size()));
}

TEST(digits_of_glass_have_the_shape_of_the_font) {
    constexpr double kFine = ClockMask::kFine;
    for (const char c : std::string("0123456789:")) {
        const auto mask = clockMask(c);
        const auto pieces = clockShape(std::string(1, c)).pieces;
        // Nothing is cut off at the edges
        for (int y = 0; y < mask.height; ++y) {
            CHECK(!mask.inside[size_t(y) * size_t(mask.width)]);
            CHECK(!mask.inside[size_t(y + 1) * size_t(mask.width) - 1]);
        }
        // How far a sample is outside of all pieces, or inside of one (negative), in points
        int inside = 0, missing = 0, stray = 0;
        for (int y = 0; y < mask.height; ++y) {
            for (int x = 0; x < mask.width; ++x) {
                const double px = (x + .5) / kFine, py = (y + .5) / kFine;
                double away = 1e9;
                for (const auto &piece : pieces) away = std::min(away, piece.distance(px, py));
                const bool in = mask.inside[size_t(y) * size_t(mask.width) + size_t(x)];
                inside += in;
                missing += in && away > .25;
                stray += !in && away < -.2;
            }
        }
        CHECK(inside > 0);
        CHECK_EQ(stray, 0);
        CHECK_EQ(missing, 0);
    }
}

// ---- Reading ----

double luminance(double r, double g, double b) {
    const auto linear = [](double c) { return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4); };
    return .2126 * linear(r) + .7152 * linear(g) + .0722 * linear(b);
}
double contrast(double a, double b) { return (std::max(a, b) + .05) / (std::min(a, b) + .05); }

static uiui::TraitCollection traitsOf(uiui::UserInterfaceStyle style) {
    uiui::TraitCollection traits;
    traits.userInterfaceStyle = style;
    return traits;
}

TEST(what_lies_on_the_wallpaper_can_be_read) {
    // White on the dark silk and on the light one, with the lock screen's shade over it, where the silk is brightest. The soft
    // shadows behind the date and the name are left out: they come on top. Lumen ID has none.
    const char *const set = std::getenv("OS_SHELL_WALLPAPER");
    const std::optional<std::string> before = set ? std::optional<std::string>(set) : std::nullopt;
    setenv("OS_SHELL_WALLPAPER", "silk", 1);
    struct Place {
        const char *name;
        double x, y, width, height;
        bool green;
        bool writing;
    };
    for (const auto [w, h] : {std::pair{1280., 800.}, {1707., 960.}, {720., 1280.}}) {
        const Place places[] = {
            {"Lumen ID", w / 2 - 22, 26, 44, 44, false, false},
            {"its checkmark", w / 2 - 22, 26, 44, 44, true, false},
            {"the date", w / 2 - 80, 100, 160, 50, false, true},
            {"the name", w / 2 - 30, h - 204, 60, 24, false, true},
        };
        for (const bool light : {false, true}) {
            const int width = int(w * 1.5), height = int(h * 1.5);
            std::vector<uint8_t> silk(size_t(width) * size_t(height) * 4);
            renderLockWallpaper(silk, width, height, width * 4, light, os_lock::SilkShade{}.of(light));
            for (const auto &place : places) {
                // The ink as it is painted: what is covered most in a picture of the glyph
                FaceIdPose pose;
                pose.green = pose.check = pose.closed = place.green;
                const auto source = faceIdImage(pose, 1.5)->source();
                const auto size = source->pixelSize();
                std::vector<uint8_t> glyph;
                REQUIRE(source->rasterize(size_t(size.width), size_t(size.height), size, glyph));
                double ink = -1;
                for (size_t at = 0; at < glyph.size() && ink < 0; at += 4) {
                    if (glyph[at + 3] == 255) ink = luminance(glyph[at + 2] / 255., glyph[at + 1] / 255., glyph[at] / 255.);
                }
                REQUIRE(ink >= 0);
                double worst = 99;
                for (int y = int(place.y * 1.5); y < int((place.y + place.height) * 1.5); ++y) {
                    for (int x = int(place.x * 1.5); x < int((place.x + place.width) * 1.5); ++x) {
                        const auto *at = &silk[size_t(y * width + x) * 4];
                        const double red = at[2] / 255., green = at[1] / 255., blue = at[0] / 255.;
                        if (place.writing) { // lets the ground through
                            const auto tone = ShellPalette::secondary.components(traitsOf(uiui::UserInterfaceStyle::Dark));
                            const auto over = [&](double ground, double value) { return ground + (value - ground) * tone.alpha; };
                            ink = luminance(over(red, tone.red), over(green, tone.green), over(blue, tone.blue));
                        }
                        worst = std::min(worst, contrast(ink, luminance(red, green, blue)));
                    }
                }
                std::printf("        %s, %s, at %.0fx%.0f: at least %.2f to 1\n", place.name, light ? "light" : "dark", w, h, worst);
                CHECK(worst >= (light ? place.green ? 1.3 : w > h ? 2.5 : 1.9 : place.green ? 3 : 4.5));
            }
        }
    }
    before ? setenv("OS_SHELL_WALLPAPER", before->c_str(), 1) : unsetenv("OS_SHELL_WALLPAPER");
}

TEST(lock_wallpaper_compresses_only_bright_highlights) {
    constexpr int kWidth = 192, kHeight = 120;
    const char *const set = std::getenv("OS_SHELL_WALLPAPER");
    const std::optional<std::string> before = set ? std::optional<std::string>(set) : std::nullopt;
    setenv("OS_SHELL_WALLPAPER", "silk", 1); // not the picture of whoever runs this
    for (const bool light : {true, false}) {
        const float shade = SilkShade{}.of(light);
        std::vector<uint8_t> pixels(size_t(kWidth * kHeight * 4)), raw(size_t(kWidth * kHeight * 4)), taken;
        const auto whole = renderLockWallpaper(pixels, kWidth, kHeight, kWidth * 4, light, shade);
        os_shell::core::renderWallpaper(raw, kWidth, kHeight, kWidth * 4, light, 0.f);
        CHECK_EQ(whole.top, shade);
        CHECK_EQ(whole.foot, shade);
        if (!light) {
            CHECK(pixels == raw); // dark wallpaper stays byte-for-byte identical
        } else {
            // Subtle gamma keeps local contrast crisp while gently deepening midtones below desktop shading
            std::vector<uint8_t> desktop(size_t(kWidth * kHeight * 4));
            os_shell::core::renderWallpaper(desktop, kWidth, kHeight, kWidth * 4, light, shade);
            double lockSum = 0, deskSum = 0;
            for (size_t i = 0; i < pixels.size(); i += 4) {
                lockSum += 19. * pixels[i] + 183. * pixels[i + 1] + 54. * pixels[i + 2];
                deskSum += 19. * desktop[i] + 183. * desktop[i + 1] + 54. * desktop[i + 2];
            }
            CHECK(lockSum < deskSum && lockSum > 0.78 * deskSum);
        }
        // The cover, the lock and the curtain get the same picture, painted beforehand or not
        SilkPrefetch silk;
        silk.start(kWidth, kHeight, light, shade);
        CHECK(!silk.take(kWidth, kHeight, !light, shade, taken)); // another picture
        silk.start(kWidth, kHeight, light, shade);
        CHECK(silk.take(kWidth, kHeight, light, shade, taken) && taken == pixels);
    }
    before ? setenv("OS_SHELL_WALLPAPER", before->c_str(), 1) : unsetenv("OS_SHELL_WALLPAPER");
}

TEST(all_writing_is_white_on_clear_glass) {
    for (const auto style : {uiui::UserInterfaceStyle::Light, uiui::UserInterfaceStyle::Dark}) {
        for (const auto &ink : {ShellPalette::primary, ShellPalette::secondary}) CHECK_EQ(ink.components(traitsOf(style)).red, 1.f);
    }
    // With the shell's soft shadow, for the lock screen is dark to its views whatever the desktop is
    CHECK(os_shell::isWhiteInk(ShellPalette::secondary, traitsOf(uiui::UserInterfaceStyle::Dark)));
    CHECK(ShellPalette::paper.components(traitsOf(uiui::UserInterfaceStyle::Dark)).red < .1f);

    const auto glass = makeGlass(20);
    const auto effect = std::dynamic_pointer_cast<uiui::GlassEffect>(glass->effect());
    REQUIRE(effect);
    CHECK(effect->style() == uiui::GlassEffectStyle::Clear);
    CHECK_EQ(clearGlassTint(0), .35);
    CHECK(std::abs(clearGlassTint(.5) - .5) < 1e-9); // stock Clear from here up
    CHECK_EQ(clearGlassTint(.8), .8);
    CHECK_EQ(clearGlassTint(1), 1.);
}

TEST(lumen_id_has_only_soft_ambient_shadow_and_no_edge) {
    EventLoop loop;
    const auto pill = makeView<LumenIdPill>(loop, [] {});
    const auto clean = [](uiui::View &view) {
        const auto &layer = view.layer();
        const bool noBg = view.backgroundColor().components(view.traitCollection()).alpha == 0;
        const bool softShadow = layer->shadowOpacity() == 0 || (layer->shadowOpacity() <= 0.30f && layer->shadowRadius() >= 6.0);
        return noBg && softShadow;
    };
    for (const auto phase : {LumenIdPhase::Scanning, LumenIdPhase::FaceDetected, LumenIdPhase::Matched, LumenIdPhase::NotRecognized, LumenIdPhase::Timeout}) {
        pill->setPhase(phase);
        pill->setNeedsLayout();
        pill->layoutIfNeeded();
        CHECK(clean(*pill));
        for (const auto &view : pill->allSubviews()) CHECK(clean(*view));
    }
}

// ---- Power ----

TEST(the_power_menu_opens_and_closes) {
    std::vector<PowerAction> done;
    const auto menu = makeView<PowerMenu>([&](PowerAction action) { done.push_back(action); });
    const auto click = [&](std::string_view name) {
        for (const auto &[id, view] : menu->controls()) {
            if (id == name) return std::static_pointer_cast<PressableView>(view)->onPrimary(), true;
        }
        return false;
    };
    CHECK(!menu->isOpen());
    CHECK(!click("power/off")); // not there yet
    CHECK(!menu->pointInside({-200, -200}));
    CHECK(click("power"));
    CHECK(menu->isOpen() && done.empty());
    CHECK(menu->pointInside({-200, -200})); // a click there closes it
    CHECK(click("power"));
    CHECK(!menu->isOpen() && done.empty());
    click("power");
    CHECK(click("power/off"));
    CHECK(!menu->isOpen());
    CHECK(done == std::vector{PowerAction::PowerOff});
}

// ---- Media ----

TEST(media_card_shows_what_plays) {
    using os_services::MediaPlayer;
    MediaPlayer player;
    player.title = "밤편지";
    CHECK(playerToShow(nullptr) == nullptr);
    CHECK(playerToShow(&player) == nullptr); // stopped
    player.status = MediaPlayer::Status::Paused;
    CHECK(playerToShow(&player) == &player);
    player.status = MediaPlayer::Status::Playing;
    CHECK(playerToShow(&player) == &player);

    const auto card = makeView<MediaCard>(MediaCard::Actions{});
    CHECK(card->isHidden());
    card->show(&player, false);
    CHECK(card->isShown() && !card->isHidden());
    CHECK_EQ(card->alpha(), 1.0);
    card->show(nullptr, false);
    CHECK(!card->isShown() && card->isHidden());
}

TEST(art_comes_from_files_only) {
    CHECK_EQ(localArtPath("file:///tmp/a%20b%ED%95%9C.png"), "/tmp/a b한.png");
    CHECK_EQ(localArtPath("file://localhost/tmp/a.png"), "/tmp/a.png");
    CHECK_EQ(localArtPath("file:///tmp/100%.png"), "/tmp/100%.png");
    CHECK_EQ(localArtPath("https://example.org/a.png"), "");
    CHECK_EQ(localArtPath("file://nothing"), "");
    CHECK_EQ(localArtPath(""), "");
}

// ---- The whole screen ----

TEST(right_password_unlocks_once) {
    Screen screen({.password = "lumen"});
    CHECK_EQ(screen.state().dots, size_t(0));
    screen.type("lumen");
    CHECK_EQ(screen.state().dots, size_t(5));
    screen.enter();
    CHECK(screen.state().checking);
    CHECK_EQ(screen.state().dots, size_t(0));
    CHECK_EQ(screen.unlocked, 0);
    CHECK(runUntil(screen.loop, [&] { return screen.unlocked > 0; }));
    screen.type("more");
    screen.enter();
    screen.loop.iterate(50ms);
    CHECK_EQ(screen.unlocked, 1);
    CHECK_EQ(screen.mock->attempts(), 1);
}

TEST(says_when_it_may_open_and_when_it_leaves) {
    EventLoop loop;
    std::vector<std::string> events;
    std::chrono::steady_clock::time_point left;
    std::chrono::nanoseconds took{};
    LockScreenOptions options;
    options.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{.password = "ab"});
    options.capsLock = false;
    options.leaveDuration = 60ms;
    options.onEngaged = [&] { if (events.empty() || events.back() != "engaged") events.push_back("engaged"); };
    options.onLeaving = [&] { events.push_back("leaving"); left = std::chrono::steady_clock::now(); };
    options.onUnlocked = [&] { events.push_back("unlocked"); took = std::chrono::steady_clock::now() - left; };
    auto controller = LockScreenController::create(loop, std::move(options));
    CHECK(events.empty());
    const auto type = [&](std::string_view text) {
        for (const char c : text) controller->handleKey(letter(c));
        controller->handleKey(press(XKB_KEY_Return));
    };
    type("x"); // a wrong one leaves nothing behind but the readiness
    CHECK(runUntil(loop, [&] { return controller->state().failures == 1; }));
    CHECK(events == std::vector<std::string>{"engaged"});
    type("ab");
    CHECK(runUntil(loop, [&] { return !events.empty() && events.back() == "unlocked"; }));
    CHECK(events == (std::vector<std::string>{"engaged", "leaving", "unlocked"}));
    CHECK(took >= 55ms && took < 200ms);
}

TEST(wrong_password_says_so_and_starts_over) {
    Screen screen;
    screen.enter(); // nothing to check
    CHECK(!screen.state().checking);
    screen.type("nope");
    screen.enter();
    screen.type("ignored"); // while it is being checked
    REQUIRE(screen.settle());
    CHECK_EQ(screen.state().dots, size_t(0));
    CHECK_EQ(screen.state().message, "비밀번호가 올바르지 않습니다");
    CHECK_EQ(screen.state().failures, 1);
    CHECK_EQ(screen.unlocked, 0);
    screen.type("lumen"); // the message stays while typing
    CHECK_EQ(screen.state().message, "비밀번호가 올바르지 않습니다");
    screen.enter();
    CHECK_EQ(screen.state().message, "");
    CHECK(runUntil(screen.loop, [&] { return screen.unlocked == 1; }));
}

TEST(many_failures_pause_without_blocking_input) {
    CHECK_EQ(LockScreenController::cooldownAfter(2).count(), 0);
    CHECK_EQ(LockScreenController::cooldownAfter(3).count(), 5);
    CHECK_EQ(LockScreenController::cooldownAfter(9).count(), 30);
    Screen screen;
    for (int attempt = 0; attempt < 3; ++attempt) {
        screen.type("nope");
        screen.enter();
        REQUIRE(screen.settle());
    }
    CHECK(screen.state().coolingDown);
    CHECK_EQ(screen.state().message, "비밀번호가 올바르지 않습니다 · 5초 후 다시 시도하세요");
    screen.type("lumen");
    screen.enter();
    CHECK(!screen.state().checking);
    CHECK_EQ(screen.state().dots, size_t(5)); // typed, and kept
    CHECK_EQ(screen.mock->attempts(), 3);
    REQUIRE(runUntil(screen.loop, [&] { return !screen.state().coolingDown; }, 6000ms));
    screen.enter();
    CHECK(runUntil(screen.loop, [&] { return screen.unlocked == 1; }));
}

TEST(dots_stop_at_the_edge) {
    Screen screen;
    screen.type(std::string(40, 'x'));
    CHECK_EQ(screen.state().dots, size_t(18));
    for (int i = 0; i < 25; ++i) screen.controller->handleKey(press(XKB_KEY_BackSpace));
    CHECK_EQ(screen.state().dots, size_t(15));
    screen.controller->handleKey(press(XKB_KEY_Escape));
    CHECK_EQ(screen.state().dots, size_t(0));
}

TEST(caps_lock_reaches_the_screen_while_checking) {
    Screen screen({.delay = 150ms});
    screen.type("x");
    screen.enter();
    screen.controller->handleKey(press(XKB_KEY_Caps_Lock));
    CHECK(screen.state().capsLock);
    CHECK(screen.settle());
}

TEST(screen_rests_between_minutes) {
    Screen screen;
    screen.loop.iterate(0ms);
    const auto fires = screen.loop.stats().timerFires;
    for (int i = 0; i < 5; ++i) screen.loop.iterate(100ms);
    CHECK_EQ(screen.loop.stats().timerFires, fires);
    CHECK(!screen.state().media);
    CHECK_EQ(screen.state().time.size(), size_t(5));
}

TEST(theme_and_battery_come_from_the_system) {
    check::TempDir fake;
    fake.write("state/system-theme", "dark\n");
    os_services::SystemControlService::Options options;
    options.sysfs = fake.path;
    options.stateDir = fake.path + "/state";
    options.binDir = options.runtimeDir = fake.path;
    options.systemBus = options.watchIme = options.watchAudio = false;
    EventLoop loop;
    LockServices services(loop, options);
    services.system.start();
    LockScreenOptions lock;
    lock.system = &services.system;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{});
    const auto controller = LockScreenController::create(loop, std::move(lock));
    CHECK(runUntil(loop, [&] { return !controller->state().light; }));
    fake.write("state/system-theme", "light\n");
    CHECK(runUntil(loop, [&] { return controller->state().light; }));
}

// ---- Mock greetd UNIX socket server ----

class MockGreetdServer {
public:
    struct Config {
        std::string expectedUser = "naen";
        std::string expectedPassword = "opensesame";
        std::vector<std::pair<std::string, std::string>> preMessages = {}; // (auth_message_type, auth_message) before secret
        std::string errorMessage = "authentication failed";
    };

    explicit MockGreetdServer(Config config) : config_(std::move(config)) {
        socketPath_ = dir_.path + "/greetd.sock";
        listenFd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (listenFd_ < 0) throw std::runtime_error("socket failed");
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, socketPath_.c_str(), socketPath_.size() + 1);
        if (bind(listenFd_, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0 || listen(listenFd_, 8) != 0) {
            close(listenFd_);
            throw std::runtime_error("bind/listen failed");
        }
        thread_ = std::thread([this] { serve(); });
    }

    ~MockGreetdServer() {
        stop_ = true;
        if (listenFd_ >= 0) shutdown(listenFd_, SHUT_RDWR);
        if (thread_.joinable()) thread_.join();
        if (listenFd_ >= 0) close(listenFd_);
    }

    const std::string &socketPath() const { return socketPath_; }

    int cancelCount() const {
        const std::lock_guard lock(mutex_);
        return cancelCount_;
    }
    int nullResponses() const {
        const std::lock_guard lock(mutex_);
        return nullResponses_;
    }
    std::string lastPassword() const {
        const std::lock_guard lock(mutex_);
        return lastPassword_;
    }
    std::vector<std::string> lastStartCmd() const {
        const std::lock_guard lock(mutex_);
        return lastStartCmd_;
    }
    std::vector<std::string> lastStartEnv() const {
        const std::lock_guard lock(mutex_);
        return lastStartEnv_;
    }

private:
    static bool readExact(int fd, void *buf, size_t len) {
        auto *p = static_cast<char *>(buf);
        size_t got = 0;
        while (got < len) {
            const ssize_t n = recv(fd, p + got, len - got, 0);
            if (n <= 0) return false;
            got += size_t(n);
        }
        return true;
    }
    static bool writeExact(int fd, const void *buf, size_t len) {
        const auto *p = static_cast<const char *>(buf);
        size_t sent = 0;
        while (sent < len) {
            const ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
            if (n <= 0) return false;
            sent += size_t(n);
        }
        return true;
    }
    static std::optional<os_services::Json> recvJson(int fd) {
        uint32_t len = 0;
        if (!readExact(fd, &len, sizeof(len)) || len == 0 || len > 65536) return std::nullopt;
        std::string body(len, '\0');
        if (!readExact(fd, body.data(), len)) return std::nullopt;
        return os_services::Json::parse(body);
    }
    static bool sendJson(int fd, const std::string &json) {
        const auto len = static_cast<uint32_t>(json.size());
        return writeExact(fd, &len, sizeof(len)) && writeExact(fd, json.data(), json.size());
    }

    void serve() {
        while (!stop_) {
            pollfd pfd{listenFd_, POLLIN, 0};
            const int ready = poll(&pfd, 1, 50);
            if (ready <= 0) continue;
            const int client = accept4(listenFd_, nullptr, nullptr, SOCK_CLOEXEC);
            if (client < 0) continue;
            handleClient(client);
            close(client);
        }
    }

    void handleClient(int fd) {
        timeval tv{2, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        auto req = recvJson(fd);
        if (!req || (*req)["type"].string() != "create_session") return;
        const std::string user = (*req)["username"].string();
        if (user != config_.expectedUser) {
            sendJson(fd, "{\"type\":\"error\",\"error_type\":\"auth_error\",\"description\":\"unknown user\"}");
            if (const auto next = recvJson(fd); next && (*next)["type"].string() == "cancel_session") {
                {
                    const std::lock_guard lock(mutex_);
                    ++cancelCount_;
                }
                sendJson(fd, "{\"type\":\"success\"}");
            }
            return;
        }

        for (const auto &[kind, text] : config_.preMessages) {
            os_services::Json msg = os_services::Json::object();
            msg.set("type", "auth_message");
            msg.set("auth_message_type", kind);
            msg.set("auth_message", text);
            if (!sendJson(fd, msg.dump())) return;
            const auto ack = recvJson(fd);
            if (!ack || (*ack)["type"].string() != "post_auth_message_response" || !(*ack)["response"].isNull()) {
                sendJson(fd, "{\"type\":\"error\",\"error_type\":\"error\",\"description\":\"expected null response\"}");
                return;
            }
            const std::lock_guard lock(mutex_);
            ++nullResponses_;
        }

        if (!sendJson(fd, "{\"type\":\"auth_message\",\"auth_message_type\":\"secret\",\"auth_message\":\"Password: \"}")) {
            return;
        }
        const auto resp = recvJson(fd);
        if (!resp || (*resp)["type"].string() != "post_auth_message_response") return;
        const std::string pw = (*resp)["response"].string();
        {
            const std::lock_guard lock(mutex_);
            lastPassword_ = pw;
        }
        if (pw != config_.expectedPassword) {
            os_services::Json err = os_services::Json::object();
            err.set("type", "error");
            err.set("error_type", "auth_error");
            err.set("description", config_.errorMessage);
            sendJson(fd, err.dump());
            if (const auto cancel = recvJson(fd); cancel && (*cancel)["type"].string() == "cancel_session") {
                {
                    const std::lock_guard lock(mutex_);
                    ++cancelCount_;
                }
                sendJson(fd, "{\"type\":\"success\"}");
            }
            return;
        }

        if (!sendJson(fd, "{\"type\":\"success\"}")) return;
        const auto start = recvJson(fd);
        if (!start || (*start)["type"].string() != "start_session") return;
        {
            const std::lock_guard lock(mutex_);
            lastStartCmd_.clear();
            for (const auto &item : (*start)["cmd"].items()) lastStartCmd_.push_back(item.string());
            lastStartEnv_.clear();
            for (const auto &item : (*start)["env"].items()) lastStartEnv_.push_back(item.string());
        }
        sendJson(fd, "{\"type\":\"success\"}");
    }

    check::TempDir dir_;
    std::string socketPath_;
    Config config_;
    int listenFd_ = -1;
    std::atomic<bool> stop_ = false;
    std::thread thread_;
    mutable std::mutex mutex_;
    int cancelCount_ = 0;
    int nullResponses_ = 0;
    std::string lastPassword_;
    std::vector<std::string> lastStartCmd_;
    std::vector<std::string> lastStartEnv_;
};

TEST(greetd_login_starts_session_with_exact_cmd_and_env) {
    MockGreetdServer server({.expectedUser = "naen", .expectedPassword = "opensesame"});
    GreetdAuthBackend::Options opts;
    opts.socketPath = server.socketPath();
    opts.user = "naen";
    opts.sessionCmd = {"uwsm", "start", "-e", "-D", "Hyprland", "hyprland.desktop"};
    opts.sessionEnv = {"XDG_SESSION_TYPE=wayland", "XDG_SESSION_DESKTOP=Hyprland", "XDG_CURRENT_DESKTOP=Hyprland"};
    GreetdAuthBackend backend(opts);

    const auto result = backend.authenticate(secretOf("opensesame"));
    CHECK(result.ok());
    CHECK_EQ(server.lastStartCmd().size(), size_t(6));
    CHECK_EQ(server.lastStartCmd()[0], "uwsm");
    CHECK_EQ(server.lastStartCmd()[5], "hyprland.desktop");
    CHECK_EQ(server.lastStartEnv().size(), size_t(3));
    CHECK_EQ(server.lastStartEnv()[0], "XDG_SESSION_TYPE=wayland");
    CHECK_EQ(server.lastStartEnv()[2], "XDG_CURRENT_DESKTOP=Hyprland");
    CHECK_EQ(server.cancelCount(), 0);
}

TEST(greetd_wrong_password_cancels_session_and_retry_succeeds) {
    MockGreetdServer server({.expectedUser = "naen", .expectedPassword = "right-password", .errorMessage = "wrong password"});
    GreetdAuthBackend::Options opts;
    opts.socketPath = server.socketPath();
    opts.user = "naen";
    GreetdAuthBackend backend(opts);

    const auto first = backend.authenticate(secretOf("wrong"));
    CHECK(first.outcome == Outcome::Denied);
    CHECK_EQ(first.message, "wrong password");
    CHECK_EQ(server.cancelCount(), 1);

    const auto second = backend.authenticate(secretOf("right-password"));
    CHECK(second.ok());
    CHECK_EQ(server.cancelCount(), 1);
    CHECK(!server.lastStartCmd().empty());
}

TEST(greetd_handles_info_and_error_auth_messages_with_null_response) {
    MockGreetdServer server({
        .expectedUser = "naen",
        .expectedPassword = "secret",
        .preMessages = {{"info", "Welcome"}, {"error", "1 previous failure"}},
    });
    GreetdAuthBackend::Options opts;
    opts.socketPath = server.socketPath();
    opts.user = "naen";
    GreetdAuthBackend backend(opts);

    const auto result = backend.authenticate(secretOf("secret"));
    CHECK(result.ok());
    CHECK_EQ(server.nullResponses(), 2);
}

TEST(greetd_json_escapes_special_and_unicode_passwords) {
    const std::string tricky = "p\"a\\s\ns\t\x01한😀";
    MockGreetdServer server({.expectedUser = "naen", .expectedPassword = tricky});
    GreetdAuthBackend::Options opts;
    opts.socketPath = server.socketPath();
    opts.user = "naen";
    GreetdAuthBackend backend(opts);

    const auto result = backend.authenticate(secretOf(tricky));
    CHECK(result.ok());
    CHECK_EQ(server.lastPassword(), tricky);
}

TEST(greetd_leaves_zero_password_bytes_in_memory) {
    // Run the mock greetd server in a separate child process so /proc/self/mem only sees GreetdAuthBackend's memory.
    check::TempDir dir;
    const std::string sockPath = dir.path + "/greetd.sock";
    const int listenFd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    REQUIRE(listenFd >= 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, sockPath.c_str(), sockPath.size() + 1);
    REQUIRE(bind(listenFd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) == 0);
    REQUIRE(listen(listenFd, 4) == 0);

    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        const int fd = accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd >= 0) {
            auto readFrame = [](int s) {
                uint32_t len = 0;
                if (recv(s, &len, sizeof(len), MSG_WAITALL) != ssize_t(sizeof(len)) || len == 0 || len > 65536) return false;
                std::string b(len, '\0');
                return recv(s, b.data(), len, MSG_WAITALL) == ssize_t(len);
            };
            auto writeFrame = [](int s, std::string_view m) {
                const auto len = static_cast<uint32_t>(m.size());
                return send(s, &len, sizeof(len), MSG_NOSIGNAL) == ssize_t(sizeof(len)) &&
                       send(s, m.data(), m.size(), MSG_NOSIGNAL) == ssize_t(m.size());
            };
            if (readFrame(fd)) {
                writeFrame(fd, "{\"type\":\"auth_message\",\"auth_message_type\":\"secret\",\"auth_message\":\"Password: \"}");
                if (readFrame(fd)) {
                    writeFrame(fd, "{\"type\":\"error\",\"error_type\":\"auth_error\",\"description\":\"denied\"}");
                    if (readFrame(fd)) writeFrame(fd, "{\"type\":\"success\"}");
                }
            }
            close(fd);
        }
        close(listenFd);
        _exit(0);
    }
    close(listenFd);

    std::vector<unsigned char> hidden;
    for (int index = 0; index < 24; ++index) hidden.push_back(static_cast<unsigned char>(('a' + index * 5 % 26) ^ 0x55));

    GreetdAuthBackend::Options opts;
    opts.socketPath = sockPath;
    opts.user = "naen";
    EventLoop loop;
    PamAuthenticator auth(loop, std::make_unique<GreetdAuthBackend>(std::move(opts)));

    Secret secret;
    for (const auto byte : hidden) {
        const char c = char(byte ^ 0x55);
        secret.append({&c, 1});
    }
    CHECK_EQ(copiesInMemory(hidden), 1);

    std::optional<AuthResult> result;
    auth.authenticate(std::move(secret), [&](const AuthResult &r) { result = r; });
    REQUIRE(runUntil(loop, [&] { return result.has_value(); }));
    CHECK(result->outcome == Outcome::Denied);

    int status = 0;
    waitpid(child, &status, 0);
    CHECK_EQ(copiesInMemory(hidden), 0);
}

TEST(greeter_user_discovery_and_controller_profile) {
    const std::string discovered = discoverDefaultUser();
    CHECK(!discovered.empty());
    CHECK(discovered != "root" && discovered != "greeter" && discovered != "nobody");
    CHECK_EQ(discovered, "naen");

    const std::string expectedDisplay = resolveUserDisplayName("naen");
    CHECK(!expectedDisplay.empty());

    EventLoop loop;
    LockScreenOptions lock;
    lock.user = "naen";
    lock.greeterMode = true;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{});
    lock.capsLock = false;
    const auto controller = LockScreenController::create(loop, std::move(lock));
    CHECK_EQ(controller->state().userName, expectedDisplay);
    CHECK(!controller->state().media);

    // Regular session lock (without explicit user) also resolves display name from GECOS
    LockScreenOptions sessionLock;
    sessionLock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{});
    sessionLock.capsLock = false;
    const auto sessionController = LockScreenController::create(loop, std::move(sessionLock));
    CHECK_EQ(sessionController->state().userName, expectedDisplay);
}

TEST(lumen_id_socket_client_streaming_and_unlock) {
    check::TempDir dir;
    const std::string sockPath = dir.path + "/lumen-id.sock";
    const int listenFd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    REQUIRE(listenFd >= 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, sockPath.c_str(), sockPath.size() + 1);
    REQUIRE(bind(listenFd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) == 0);
    REQUIRE(listen(listenFd, 4) == 0);

    std::atomic<bool> sawVerify{false};
    std::thread server([listenFd, &sawVerify] {
        const int cfd = accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC);
        if (cfd >= 0) {
            char buf[512]{};
            const ssize_t n = recv(cfd, buf, sizeof(buf) - 1, 0);
            if (n > 0 && std::string_view(buf, size_t(n)).find("\"verify\"") != std::string_view::npos) {
                sawVerify.store(true);
            }
            const char *e1 = "{\"event\":\"scanning\"}\n";
            const char *e2 = "{\"event\":\"face_detected\"}\n";
            const char *e3 = "{\"event\":\"matched\",\"score\":0.71}\n";
            [[maybe_unused]] auto w1 = send(cfd, e1, std::strlen(e1), MSG_NOSIGNAL);
            std::this_thread::sleep_for(30ms);
            [[maybe_unused]] auto w2 = send(cfd, e2, std::strlen(e2), MSG_NOSIGNAL);
            std::this_thread::sleep_for(30ms);
            [[maybe_unused]] auto w3 = send(cfd, e3, std::strlen(e3), MSG_NOSIGNAL);
            close(cfd);
        }
        close(listenFd);
    });

    EventLoop loop;
    LumenIdSocketClient client(loop, {.socketPath = sockPath, .user = "naen", .issueApproval = true});
    bool unlocked = false;
    LockScreenOptions lock;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{});
    lock.biometric = &client;
    lock.capsLock = false;
    lock.onUnlocked = [&] { unlocked = true; };
    const auto controller = LockScreenController::create(loop, std::move(lock));

    REQUIRE(runUntil(loop, [&] { return unlocked; }, 3000ms));
    CHECK(sawVerify.load());
    CHECK_EQ(controller->state().lumenId, "matched");
    CHECK(controller->state().unlocked);
    server.join();
}

// lumen-idd as a script: one answer after another, each to a connection of its own. "..." keeps it open, silent, until the
// client goes.
struct FakeDaemon {
    check::TempDir dir;
    const std::string socketPath = dir.path + "/lumen-id.sock";
    std::vector<std::string> requests; // after finish()

    explicit FakeDaemon(std::vector<std::string> answers) {
        fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);
        if (bind(fd_, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0 || listen(fd_, 4) != 0) std::abort();
        thread_ = std::thread([this, answers = std::move(answers)] {
            for (auto answer : answers) {
                const int client = accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
                if (client < 0) return;
                const bool stays = answer.ends_with("...");
                if (stays) answer.resize(answer.size() - 3);
                char buffer[512];
                ssize_t size = recv(client, buffer, sizeof(buffer), 0);
                std::string request(buffer, size_t(std::max<ssize_t>(size, 0)));
                [[maybe_unused]] const auto sent = send(client, answer.data(), answer.size(), MSG_NOSIGNAL);
                while (stays && (size = recv(client, buffer, sizeof(buffer), 0)) > 0) request.append(buffer, size_t(size));
                close(client);
                requests.push_back(std::move(request));
            }
        });
    }
    ~FakeDaemon() { finish(); }
    void finish() {
        if (!thread_.joinable()) return;
        shutdown(fd_, SHUT_RD); // wakes accept()
        thread_.join();
        close(fd_);
    }

private:
    int fd_ = -1;
    std::thread thread_;
};

TEST(lumen_id_scan_begun_by_an_observer_goes_on) {
    // The first connection ends together with its answer. That end is not one of the second scan.
    FakeDaemon daemon({"{\"event\":\"scanning\"}\n{\"event\":\"not_recognized\"}\n{\"event\":\"timeout\"}\n",
                       "{\"event\":\"scanning\"}\n{\"event\":\"matched\"}\n"});
    EventLoop loop;
    LumenIdSocketClient client(loop, {.socketPath = daemon.socketPath, .user = "na\nen\""});
    std::vector<LumenIdPhase> phases;
    int late = 0, second = 0;
    client.subscribe([&](LumenIdPhase phase, const std::string &) {
        phases.push_back(phase);
        client.unsubscribe(second); // before its turn
        if (phase == LumenIdPhase::NotRecognized) client.startScan();
    });
    second = client.subscribe([&](LumenIdPhase, const std::string &) { ++late; });
    client.startScan();
    CHECK(runUntil(loop, [&] { return client.phase() == LumenIdPhase::Matched; }));
    CHECK((phases == std::vector{LumenIdPhase::Scanning, LumenIdPhase::NotRecognized, LumenIdPhase::Scanning, LumenIdPhase::Matched}));
    CHECK_EQ(late, 0);
    daemon.finish();
    REQUIRE(daemon.requests.size() == 2);
    CHECK_EQ(std::ranges::count(daemon.requests[0], '\n'), 1); // nobody's name is another command
}

TEST(lumen_id_does_not_wait_for_ever) {
    FakeDaemon daemon({"{\"event\":\"scanning\"}\n...", "{\"event\":\"scanning\"}\n" + std::string(100000, 'x') + "...", "{\"event\":\"scanning\"}\n[}\n{\"event\":7}\n"});
    EventLoop loop;
    LumenIdSocketClient client(loop, {.socketPath = daemon.socketPath, .user = "naen", .longestSilence = 150ms});
    std::vector<LumenIdPhase> phases;
    client.subscribe([&](LumenIdPhase phase, const std::string &) { phases.push_back(phase); });
    for (int round = 0; round < 3; ++round) { // it says nothing more, or no end comes, or nothing that makes sense
        const auto start = Clock::now();
        phases.clear();
        client.startScan();
        CHECK(runUntil(loop, [&] { return phases.size() == 2; }));
        CHECK((phases == std::vector{LumenIdPhase::Scanning, LumenIdPhase::Timeout}));
        if (round == 0) CHECK(Clock::now() - start >= 150ms);
    }
    const auto wakeups = loop.stats().wakeups;
    loop.iterate(200ms);
    CHECK(loop.stats().wakeups <= wakeups + 1); // the end of our own limit: nothing is left running
    daemon.finish();
    REQUIRE(daemon.requests.size() == 3);
    CHECK(daemon.requests[0].find("\"cancel\"") != std::string::npos);
}

TEST(lumen_id_match_that_nobody_used_is_taken_back) {
    for (const bool greeter : {true, false}) {
        FakeDaemon daemon({"{\"event\":\"matched\"}\n", "{\"ok\":true}\n"});
        EventLoop loop;
        LumenIdSocketClient client(loop, {.socketPath = daemon.socketPath, .user = "naen", .issueApproval = greeter});
        client.startScan();
        CHECK(runUntil(loop, [&] { return client.phase() == LumenIdPhase::Matched; }));
        client.cancel();
        client.cancel(); // once is enough
        CHECK(client.phase() == LumenIdPhase::Matched);
        if (greeter) std::this_thread::sleep_for(50ms);
        daemon.finish();
        REQUIRE(daemon.requests.size() == (greeter ? 2u : 1u));
        if (greeter) CHECK(daemon.requests[1].find("\"cancel\"") != std::string::npos && daemon.requests[1].find("\"naen\"") != std::string::npos);
    }
}

TEST(lumen_id_not_recognized_retry_and_cancel_on_password) {
    EventLoop loop;
    MockBiometricClient client(loop, {
        .mode = MockBiometricClient::Mode::NotRecognized,
        .detectDelay = 20ms,
        .finishDelay = 50ms,
    });
    bool unlocked = false;
    LockScreenOptions lock;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{.password = "lumen"});
    lock.biometric = &client;
    lock.capsLock = false;
    lock.onUnlocked = [&] { unlocked = true; };
    const auto controller = LockScreenController::create(loop, std::move(lock));

    CHECK_EQ(controller->state().lumenId, "scanning");
    REQUIRE(runUntil(loop, [&] { return controller->state().lumenId == "not_recognized"; }));
    CHECK(!unlocked);

    // Retry control must be exposed when not_recognized
    controller->view()->setFrame({0, 0, 1280, 800});
    const auto ctrls = controller->controls();
    bool hasLumenControl = false;
    for (const auto &[name, pt] : ctrls) {
        if (name == "lumen-id") hasLumenControl = true;
    }
    CHECK(hasLumenControl);

    // Restart scan, then type password and submit -> cancels biometric and unlocks
    client.startScan();
    CHECK_EQ(controller->state().lumenId, "scanning");
    for (char c : std::string_view("lumen")) controller->handleKey(letter(c));
    controller->handleKey(press(XKB_KEY_Return));
    CHECK_EQ(controller->state().lumenId, "timeout"); // cancelled immediately on submit
    REQUIRE(runUntil(loop, [&] { return unlocked; }));
}

TEST(lumen_id_unavailable_stays_hidden) {
    EventLoop loop;
    LumenIdSocketClient client(loop, {.socketPath = "/tmp/nonexistent-lumen-id-sock-12345", .user = "naen"});
    LockScreenOptions lock;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{});
    lock.biometric = &client;
    lock.capsLock = false;
    const auto controller = LockScreenController::create(loop, std::move(lock));
    CHECK_EQ(controller->state().lumenId, "hidden");
    CHECK(!client.isLikely()); // so the clock does not wait for it
}

TEST(a_cover_becomes_the_curtain) {
    Screen screen;
    screen.controller->view()->setFrame({0, 0, 1280, 800});
    screen.controller->view()->layoutIfNeeded();
    screen.controller->veil(0.004);
    screen.controller->arrive(0);
    const auto wallpaper = screen.controller->becomeCurtain();
    const auto &left = screen.controller->view()->subviews();
    REQUIRE(left.size() == 1);
    CHECK(left.front() == wallpaper);
    CHECK_EQ(wallpaper->alpha(), 1.0);
}

TEST(greetd_biometric_immediate_success_and_fallback) {
    check::TempDir dir;
    const std::string sockPath = dir.path + "/greetd-bio.sock";
    const int listenFd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    REQUIRE(listenFd >= 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, sockPath.c_str(), sockPath.size() + 1);
    REQUIRE(bind(listenFd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) == 0);
    REQUIRE(listen(listenFd, 4) == 0);

    std::thread server([listenFd] {
        auto readFrame = [](int s, std::string &out) {
            uint32_t len = 0;
            if (recv(s, &len, sizeof(len), MSG_WAITALL) != ssize_t(sizeof(len)) || len == 0 || len > 65536) return false;
            out.assign(len, '\0');
            return recv(s, out.data(), len, MSG_WAITALL) == ssize_t(len);
        };
        auto writeFrame = [](int s, std::string_view m) {
            const auto len = static_cast<uint32_t>(m.size());
            return send(s, &len, sizeof(len), MSG_NOSIGNAL) == ssize_t(sizeof(len)) &&
                   send(s, m.data(), m.size(), MSG_NOSIGNAL) == ssize_t(m.size());
        };

        // Connection 1: pam_lumen_id.so approved -> immediate success -> start_session -> success
        if (int fd = accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC); fd >= 0) {
            std::string req;
            if (readFrame(fd, req)) {
                writeFrame(fd, "{\"type\":\"success\"}");
                if (readFrame(fd, req)) {
                    writeFrame(fd, "{\"type\":\"success\"}");
                }
            }
            close(fd);
        }
        // Connection 2: approval expired -> greetd asks for password -> client cancels
        if (int fd = accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC); fd >= 0) {
            std::string req;
            if (readFrame(fd, req)) {
                writeFrame(fd, "{\"type\":\"auth_message\",\"auth_message_type\":\"secret\",\"auth_message\":\"Password: \"}");
                if (readFrame(fd, req)) {
                    writeFrame(fd, "{\"type\":\"success\"}");
                }
            }
            close(fd);
        }
        close(listenFd);
    });

    GreetdAuthBackend::Options opts;
    opts.socketPath = sockPath;
    opts.user = "naen";
    GreetdAuthBackend backend(std::move(opts));
    const auto r1 = backend.authenticateBiometric();
    CHECK(r1.outcome == Outcome::Success);
    const auto r2 = backend.authenticateBiometric();
    CHECK(r2.outcome == Outcome::Denied);
    server.join();
}

TEST(pam_biometric_respects_account_rules) {
    PamDirectory pam;
    pam.directory.write("login", pam.password + "account required pam_permit.so\n");
    CHECK(pam.backend("login").authenticateBiometric().outcome == Outcome::Success);

    pam.directory.write("login", pam.password + "account required pam_deny.so\n");
    CHECK(pam.backend("login").authenticateBiometric().outcome == Outcome::Denied);
}

TEST(pam_biometric_respects_faillock) {
    PamDirectory pam;
    // As /etc/pam.d has it, with a tally of its own
    std::filesystem::create_directory(pam.directory.path + "/tally");
    const std::string faillock = "pam_faillock.so dir=" + pam.directory.path + "/tally deny=3 ";
    pam.directory.write("hyprlock", "auth required " + faillock + "preauth\nauth [default=die] " + faillock + "authfail\n");
    pam.directory.write("login", "account required pam_permit.so\n");
    pam.directory.write("os-lock-face", "auth required " + faillock + "preauth\nauth required pam_permit.so\n");
    auto backend = pam.backend();
    CHECK(backend.authenticateBiometric().outcome == Outcome::Success);
    for (int attempt = 0; attempt < 3; ++attempt) CHECK(backend.authenticate(secretOf("nope")).outcome == Outcome::Denied);
    CHECK(backend.authenticateBiometric().outcome == Outcome::Denied);
    CHECK(pam.backend().authenticateBiometric().outcome == Outcome::Denied); // nor for a lock that starts now

    std::filesystem::remove_all(pam.directory.path + "/tally");
    std::filesystem::create_directory(pam.directory.path + "/tally");
    CHECK(backend.authenticateBiometric().outcome == Outcome::Success);
    pam.directory.write("login", "account required pam_deny.so\n"); // the account rules count all the same
    CHECK(backend.authenticateBiometric().outcome == Outcome::Denied);
}

TEST(wrong_passwords_end_face_unlock_on_every_screen) {
    EventLoop loop;
    MockBiometricClient client(loop, {.mode = MockBiometricClient::Mode::Matched, .detectDelay = 5ms, .finishDelay = 10ms});
    int unlocked = 0;
    const auto screen = [&] {
        LockScreenOptions lock;
        lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{.password = "lumen"});
        lock.biometric = &client;
        lock.biometricAutoStart = false;
        lock.capsLock = false;
        lock.onUnlocked = [&] { ++unlocked; };
        return LockScreenController::create(loop, std::move(lock));
    };
    const auto one = screen(), two = screen();
    const auto fail = [&](const std::shared_ptr<LockScreenController> &where) {
        const int before = where->state().failures;
        where->handleKey(letter('x'));
        where->handleKey(press(XKB_KEY_Return));
        return runUntil(loop, [&] { return where->state().failures == before + 1; });
    };
    REQUIRE(fail(one));
    REQUIRE(fail(two));
    CHECK(!client.isBlocked());
    REQUIRE(fail(one));
    CHECK(client.isBlocked());
    CHECK_EQ(one->state().lumenId, "hidden");
    CHECK_EQ(two->state().lumenId, "hidden");
    client.startScan(); // the face is there, and matches
    loop.iterate(60ms);
    runUntil(loop, [&] { return unlocked > 0; }, 300ms);
    CHECK_EQ(client.phase(), LumenIdPhase::Hidden);
    CHECK_EQ(unlocked, 0);
    for (const char c : std::string_view("lumen")) one->handleKey(letter(c)); // the password still does
    one->handleKey(press(XKB_KEY_Return));
    CHECK(runUntil(loop, [&] { return unlocked == 1; }));
}

TEST(a_match_does_not_outlive_sleep_or_its_time) {
    EventLoop loop;
    MockBiometricClient client(loop, {.mode = MockBiometricClient::Mode::MatchedWait, .detectDelay = 5ms, .finishDelay = 10ms});
    double slept = 100;
    bool unlocked = false;
    LockScreenOptions lock;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{});
    lock.biometric = &client;
    lock.biometricAutoStart = false; // as --before-sleep
    lock.capsLock = false;
    lock.biometricMatchLifetime = 300ms;
    lock.secondsAsleep = [&] { return slept; };
    lock.onUnlocked = [&] { unlocked = true; };
    const auto controller = LockScreenController::create(loop, std::move(lock));
    const auto phase = [&] { return controller->state().lumenId; };
    const auto space = [&] { controller->handleKey(press(XKB_KEY_space, " ")); };
    CHECK_EQ(phase(), "hidden");

    slept += 60; // the lid is opened: the face is looked at by itself
    space();
    CHECK_EQ(phase(), "scanning");
    REQUIRE(runUntil(loop, [&] { return phase() == "matched"; }));

    slept += 60; // it matched before the machine slept
    space();
    CHECK_EQ(phase(), "scanning");
    CHECK(!controller->state().checking);
    REQUIRE(runUntil(loop, [&] { return phase() == "matched"; }));

    loop.iterate(1ms);
    std::this_thread::sleep_for(350ms); // too long ago
    space();
    CHECK_EQ(phase(), "scanning");
    REQUIRE(runUntil(loop, [&] { return phase() == "matched"; }));
    CHECK(!unlocked);
    space();
    CHECK(runUntil(loop, [&] { return unlocked; }));
}

TEST(a_match_goes_back_up_and_leaves_a_prompt) {
    EventLoop loop;
    MockBiometricClient client(loop, {.mode = MockBiometricClient::Mode::MatchedWait, .detectDelay = 5ms, .finishDelay = 10ms});
    bool unlocked = false;
    LockScreenOptions lock;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{});
    lock.biometric = &client;
    lock.capsLock = false;
    lock.onUnlocked = [&] { unlocked = true; };
    const auto controller = LockScreenController::create(loop, std::move(lock));
    const auto find = [&](std::string_view name) {
        const auto all = controller->controls();
        return std::any_of(all.begin(), all.end(), [&](const auto &control) { return control.first == name; });
    };
    CHECK(find("submit") && !find("dismiss") && !find("retry"));
    REQUIRE(runUntil(loop, [&] { return controller->state().lumenId == "matched"; }));
    CHECK(find("dismiss") && !find("submit"));
    CHECK(find("lumen-id")); // the checkmark is there
    CHECK(runUntil(loop, [&] { return !find("lumen-id"); }, 1500ms));
    CHECK(find("dismiss"));
    CHECK_EQ(controller->state().lumenId, "matched"); // and is still what is waited with
    const auto fires = loop.stats().timerFires;
    for (int i = 0; i < 5; ++i) loop.iterate(60ms);
    CHECK_EQ(loop.stats().timerFires, fires);
    controller->handleKey(press(XKB_KEY_space, " "));
    CHECK(runUntil(loop, [&] { return unlocked; }));
}

TEST(lumen_id_comes_down_again_after_it_went_up) {
    EventLoop loop;
    const auto pill = makeView<LumenIdPill>(loop, [] {});
    CHECK(!pill->isVisible());
    pill->setPhase(LumenIdPhase::Matched);
    CHECK(pill->isVisible());
    pill->retract();
    CHECK(!pill->isVisible());
    pill->setPhase(LumenIdPhase::Scanning);
    CHECK(pill->isVisible());
    const auto fires = loop.stats().timerFires;
    for (int i = 0; i < 3; ++i) loop.iterate(40ms);
    CHECK(loop.stats().timerFires > fires); // and moves again
    pill->setPhase(LumenIdPhase::Hidden);
    CHECK(!pill->isVisible());
}

TEST(lumen_id_comes_to_rest) {
    EventLoop loop;
    std::vector<std::shared_ptr<LumenIdPill>> pills;
    for (const auto phase : {LumenIdPhase::Matched, LumenIdPhase::NotRecognized, LumenIdPhase::Timeout, LumenIdPhase::Hidden}) {
        pills.push_back(makeView<LumenIdPill>(loop, [] {}));
        pills.back()->setPhase(LumenIdPhase::Scanning);
        pills.back()->setPhase(phase);
    }
    const auto end = Clock::now() + 2500ms;
    while (Clock::now() < end) loop.iterate(20ms);
    const auto fires = loop.stats().timerFires;
    CHECK(fires > 20);
    for (int i = 0; i < 5; ++i) loop.iterate(60ms);
    CHECK_EQ(loop.stats().timerFires, fires);
    pills.back()->setPhase(LumenIdPhase::Scanning); // which never does
    for (int i = 0; i < 5; ++i) loop.iterate(60ms);
    CHECK(loop.stats().timerFires > fires);
}

TEST(lumen_id_wait_for_key_dismiss) {
    check::TempDir dir;
    const std::string sockPath = dir.path + "/lumen-id-wait.sock";
    const int listenFd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    REQUIRE(listenFd >= 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, sockPath.c_str(), sockPath.size() + 1);
    REQUIRE(bind(listenFd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) == 0);
    REQUIRE(listen(listenFd, 4) == 0);

    std::thread server([listenFd] {
        const int cfd = accept4(listenFd, nullptr, nullptr, SOCK_CLOEXEC);
        if (cfd >= 0) {
            char buf[512]{};
            [[maybe_unused]] auto n = recv(cfd, buf, sizeof(buf) - 1, 0);
            const char *msg = "{\"event\":\"scanning\"}\n{\"event\":\"matched\",\"score\":0.81,\"autoDismiss\":false}\n";
            [[maybe_unused]] auto w = send(cfd, msg, std::strlen(msg), MSG_NOSIGNAL);
            close(cfd);
        }
        close(listenFd);
    });

    EventLoop loop;
    LumenIdSocketClient client(loop, {.socketPath = sockPath, .user = "naen"});
    bool unlocked = false;
    LockScreenOptions lock;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{});
    lock.biometric = &client;
    lock.capsLock = false;
    lock.onUnlocked = [&] { unlocked = true; };
    const auto controller = LockScreenController::create(loop, std::move(lock));

    REQUIRE(runUntil(loop, [&] { return controller->state().lumenId == "matched"; }, 2000ms));
    // Must stay locked until a non-modifier key is pressed
    loop.iterate(200ms);
    CHECK(!controller->state().unlocked);
    CHECK(!unlocked);

    // Pure modifier key must NOT dismiss
    controller->handleKey(press(XKB_KEY_Shift_L));
    loop.iterate(80ms);
    CHECK(!controller->state().unlocked);

    // Space (or any regular key) dismisses cleanly
    controller->handleKey(press(XKB_KEY_space, " "));
    REQUIRE(runUntil(loop, [&] { return unlocked; }, 2000ms));
    CHECK(controller->state().unlocked);
    server.join();
}

TEST(clock_stays_fixed_when_lumen_id_changes) {
    EventLoop loop;
    MockBiometricClient client(loop, {
        .mode = MockBiometricClient::Mode::NotRecognized,
        .detectDelay = 20ms,
        .finishDelay = 50ms,
    });
    LockScreenOptions lock;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{});
    lock.biometric = &client;
    lock.capsLock = false;
    const auto controller = LockScreenController::create(loop, std::move(lock));
    const auto root = controller->view();
    root->setFrame({0, 0, 1280, 800});
    root->layoutIfNeeded();

    auto findClock = [&]() -> std::shared_ptr<uiui::View> {
        for (const auto &sub : root->subviews()) {
            if (std::dynamic_pointer_cast<ClockView>(sub)) return sub;
        }
        return nullptr;
    };
    const auto clock = findClock();
    REQUIRE(clock != nullptr);
    const double yScanning = clock->center().y;

    REQUIRE(runUntil(loop, [&] { return controller->state().lumenId == "not_recognized"; }));
    root->layoutIfNeeded();
    CHECK_EQ(clock->center().y, yScanning);

    client.cancel();
    root->layoutIfNeeded();
    CHECK_EQ(clock->center().y, yScanning);
}

TEST(any_key_retries_lumen_id_after_failure) {
    EventLoop loop;
    MockBiometricClient client(loop, {
        .mode = MockBiometricClient::Mode::NotRecognized,
        .detectDelay = 20ms,
        .finishDelay = 50ms,
    });
    LockScreenOptions lock;
    lock.auth = std::make_unique<MockAuthBackend>(MockAuthBackend::Options{.password = "lumen"});
    lock.biometric = &client;
    lock.capsLock = false;
    const auto controller = LockScreenController::create(loop, std::move(lock));

    REQUIRE(runUntil(loop, [&] { return controller->state().lumenId == "not_recognized"; }));

    // Space retries without inserting a dot into the empty password field
    controller->handleKey(press(XKB_KEY_space, " "));
    CHECK_EQ(controller->state().lumenId, "scanning");
    CHECK_EQ(controller->state().dots, size_t(0));

    REQUIRE(runUntil(loop, [&] { return controller->state().lumenId == "not_recognized"; }));

    // Modifier key also triggers retry without adding dots
    controller->handleKey(press(XKB_KEY_Shift_L));
    CHECK_EQ(controller->state().lumenId, "scanning");
    CHECK_EQ(controller->state().dots, size_t(0));

    REQUIRE(runUntil(loop, [&] { return controller->state().lumenId == "not_recognized"; }));

    // Typing a regular character retries in the background while keeping the keystroke
    controller->handleKey(letter('l'));
    CHECK_EQ(controller->state().lumenId, "scanning");
    CHECK_EQ(controller->state().dots, size_t(1));
}

int main(int argc, char **argv) {
    return check::runAll(argc, argv);
}
