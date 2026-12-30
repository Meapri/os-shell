// Everything that needs no compositor. PAM runs for real, but only with configurations in a scratch
// directory: the system's would count failures against the account of whoever runs this.
#include "../../../services/tests/check.hpp"

#include "clock_view.hpp"
#include "lock_screen_controller.hpp"
#include "media_card.hpp"
#include "minute_clock.hpp"
#include "os_shell/core/wallpaper_panel.hpp"
#include "password_input.hpp"
#include "silk_wallpaper_view.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon-keysyms.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>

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

TEST(korean_date_and_time) {
    std::tm time{};
    time.tm_mon = 11, time.tm_mday = 30, time.tm_wday = 3, time.tm_hour = 9, time.tm_min = 5;
    CHECK_EQ(koreanDate(time), "12월 30일 수요일");
    CHECK_EQ(clockText(time), "09:05");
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

TEST(digits_keep_their_width) {
    const auto ones = renderClock("11:11", 112, 1.5, false), eights = renderClock("08:48", 112, 1.5, false);
    CHECK_EQ(ones.width, eights.width);
    CHECK_EQ(ones.height, eights.height);
    CHECK(eights.width > 300 && eights.height > 100);
    CHECK_EQ(eights.pixels.size(), size_t(eights.width) * size_t(eights.height) * 4);
    int covered = 0, invalid = 0;
    for (size_t at = 0; at < eights.pixels.size(); at += 4) {
        const auto *p = &eights.pixels[at];
        covered += p[3] > 128;
        invalid += p[0] > p[3] || p[1] > p[3] || p[2] > p[3]; // not premultiplied
    }
    CHECK(covered > eights.width * eights.height / 8);
    CHECK_EQ(invalid, 0);
    // Nothing is cut off at the edges
    for (int y = 0; y < eights.height; ++y) CHECK(eights.pixels[size_t(y) * size_t(eights.width) * 4 + 3] == 0);
}

// ---- Power ----

TEST(power_needs_two_clicks_in_time) {
    EventLoop loop;
    int changes = 0;
    PowerConfirmation confirmation(loop, [&] { ++changes; }, 80ms);
    CHECK(!confirmation.click(PowerAction::PowerOff));
    CHECK(confirmation.armed() == PowerAction::PowerOff);
    CHECK(confirmation.click(PowerAction::PowerOff));
    CHECK(!confirmation.armed());
    CHECK_EQ(changes, 2);

    CHECK(!confirmation.click(PowerAction::PowerOff));
    CHECK(runUntil(loop, [&] { return !confirmation.armed(); }, 500ms));
    CHECK(!confirmation.click(PowerAction::PowerOff)); // too late, so it asks again
    // Another button is another question
    CHECK(!confirmation.click(PowerAction::Reboot));
    CHECK(confirmation.armed() == PowerAction::Reboot);
    confirmation.cancel();
    CHECK(!confirmation.armed());
    CHECK_EQ(PowerConfirmation::kTimeout.count(), 4000);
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

int main(int argc, char **argv) {
    return check::runAll(argc, argv);
}
