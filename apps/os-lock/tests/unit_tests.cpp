// Everything that needs no compositor. PAM runs for real, but only with configurations in a scratch
// directory: the system's would count failures against the account of whoever runs this.
#include "../../../services/tests/check.hpp"

#include "clock_view.hpp"
#include "glass_writing.hpp"
#include "greetd_auth.hpp"
#include "ime_watch.hpp"
#include "lock_screen_controller.hpp"
#include "lumen_id_pill.hpp"
#include "media_card.hpp"
#include "minute_clock.hpp"
#include "os_services/json.hpp"
#include "os_shell/core/wallpaper_panel.hpp"
#include "password_input.hpp"
#include "silk_wallpaper_view.hpp"

#include "Scene/ImageContent.h"
#include "UiUi/Text/StringLayout/StringLayout.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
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
    CHECK_EQ(clockText(time), "9:05");
    time.tm_hour = 14, time.tm_min = 36;
    CHECK_EQ(clockText(time), "2:36");
    time.tm_hour = 12;
    CHECK_EQ(clockText(time), "12:36");
    time.tm_mon = 0, time.tm_mday = 3, time.tm_wday = 0, time.tm_hour = 0, time.tm_min = 0;
    CHECK_EQ(koreanDate(time), "1월 3일 일요일");
    CHECK_EQ(clockText(time), "12:00");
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

// Coverage of the glyphs themselves against that of the circles they are made of, in samples of a sixth of a point
TEST(glass_writing_has_the_shape_of_the_font) {
    const auto font = uiui::Font::systemFont(ClockView::kSize, uiui::FontWeight::Medium);
    for (const char *time : {"1:47", "2:36", "8:59", "12:00"}) {
        uiui::Label line;
        line.setFont(font);
        line.setText(time);
        const auto size = line.sizeThatFits({1280, 400});
        const auto discs = traceWriting(time, font, size);
        CHECK(discs->size() > 50 && discs->size() < 550); // what a frame costs grows with them
        CHECK(traceWriting(time, font, size) == discs);   // the next screen has it for nothing

        uiui::TextAttributes attributes;
        attributes.font = font;
        const auto layout = uiui::StringLayout::create(uiui::AttributedString(time, attributes), {});
        const auto image = layout->image({std::ceil(size.width), std::ceil(size.height)}, 6, {0, 0});
        const auto extent = image->source()->pixelSize();
        const int width = int(extent.width), height = int(extent.height);
        std::vector<uint8_t> pixels;
        REQUIRE(image->source()->rasterize(size_t(width), size_t(height), extent, pixels));
        int inked = 0, wrong = 0;
        for (int y = 0; y < height; y += 3) {
            for (int x = 0; x < width; x += 3) {
                const bool glyph = pixels[size_t(y * width + x) * 4 + 3] >= 128;
                const bool glass = std::any_of(discs->begin(), discs->end(), [&](const Disc &disc) {
                    return std::hypot((x + .5) / 6 - disc.x, (y + .5) / 6 - disc.y) <= disc.r;
                });
                inked += glyph;
                wrong += glyph != glass;
            }
        }
        std::printf("        %s: %zu circles, %.1f %% of it off\n", time, discs->size(), 100. * wrong / inked);
        CHECK(wrong < inked * .04);
    }
}

// ---- Reading ----

double luminance(double r, double g, double b) {
    const auto linear = [](double c) { return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4); };
    return .2126 * linear(r) + .7152 * linear(g) + .0722 * linear(b);
}
double contrast(double a, double b) { return (std::max(a, b) + .05) / (std::min(a, b) + .05); }

TEST(white_writing_lies_where_the_silk_carries_it) {
    // What lies on the wallpaper itself is white in light as well, with a soft shadow, as on the approved pictures. In dark the
    // silk alone has to carry it. In light the shadow has to help: without it the photo on the approved light picture has 1.46 to
    // 1 behind the date, and the brightest fold of this silk 1.43 behind the machine. A brighter silk would need another ink.
    struct Place {
        const char *name;
        double x, y, width, height;
    };
    for (const auto [w, h] : {std::pair{1280., 800.}, {1707., 960.}, {720., 1280.}}) {
        const Place places[] = {
            {"Lumen ID", w / 2 - 22, 40, 44, 44},
            {"the date", w / 2 - 80, 106, 160, 22},
            {"the name", w / 2 - 20, h - 116, 40, 24},
            {"the hint", w / 2 - 100, h - 80, 200, 18},
            {"the machine", w - 186, 14, 172, 24},
        };
        for (const bool light : {false, true}) {
            const int width = int(w * 1.5), height = int(h * 1.5);
            std::vector<uint8_t> pixels(size_t(width) * size_t(height) * 4);
            os_shell::core::renderSilk(pixels, width, height, width * 4, light);
            for (const auto &place : places) {
                double worst = 99;
                for (int y = int(place.y * 1.5); y < int((place.y + place.height) * 1.5); ++y) {
                    for (int x = int(place.x * 1.5); x < int((place.x + place.width) * 1.5); ++x) {
                        const auto *at = &pixels[size_t(y * width + x) * 4];
                        worst = std::min(worst, contrast(1, luminance(at[2] / 255., at[1] / 255., at[0] / 255.)));
                    }
                }
                std::printf("        %s, %s, at %.0fx%.0f: at least %.2f to 1\n", place.name, light ? "light" : "dark", w, h, worst);
                CHECK(worst >= (light ? 1.4 : 4.5));
            }
        }
    }
}

// ---- The input method ----

TEST(the_input_method_is_asked_directly) {
    check::TempDir dir;
    const std::string path = dir.path + "/hanul-ime.sock";
    EventLoop loop;
    ImeWatch ime(loop);
    ime.start(path); // not running
    CHECK(ime.mode() == ImeWatch::Mode::None);
    const int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    REQUIRE(bind(server, reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0 && listen(server, 1) == 0);
    int changes = 0;
    ime.changed.connect([&] { ++changes; });
    ime.start(path);
    const int client = accept4(server, nullptr, nullptr, SOCK_CLOEXEC);
    REQUIRE(client >= 0);
    char asked[16]{};
    CHECK_EQ(recv(client, asked, sizeof(asked), 0), ssize_t(6));
    CHECK_EQ(std::string(asked), "watch\n");
    const auto say = [&](std::string_view text) { return send(client, text.data(), text.size(), MSG_NOSIGNAL) == ssize_t(text.size()); };
    CHECK(say("{\"mode\":\"han")); // in two parts
    loop.iterate(5ms);
    CHECK(say("gul\",\"composing\":false}\n{\"mode\":\"hangul\",\"composing\":true}\n"));
    CHECK(runUntil(loop, [&] { return ime.mode() == ImeWatch::Mode::Hangul; }));
    CHECK(say("{\"mode\":\"en\"}\n"));
    CHECK(runUntil(loop, [&] { return ime.mode() == ImeWatch::Mode::Latin; }));
    CHECK_EQ(changes, 2);
    close(client);
    CHECK(runUntil(loop, [&] { return ime.mode() == ImeWatch::Mode::None; }));
    const auto wakeups = loop.stats().wakeups;
    loop.iterate(50ms); // and it is not listened to any longer
    CHECK_EQ(loop.stats().wakeups, wakeups + 1);
    close(server);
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

TEST(power_menu_opens_only_when_asked) {
    EventLoop loop;
    std::vector<PowerAction> done;
    const auto bar = makeView<PowerBar>(loop, [&](PowerAction action) { done.push_back(action); });
    bar->setFrame({0, 0, PowerBar::kWidth, PowerBar::kHeight});
    const auto click = [&](std::string_view id) {
        for (const auto &[name, view] : bar->controls()) {
            if (id == name) return std::static_pointer_cast<uiui::Button>(view)->sendActionsForControlEvents(uiui::ControlEvent::TouchUpInside), true;
        }
        return false;
    };
    CHECK_EQ(bar->controls().size(), size_t(1));
    CHECK(!click("power/off"));
    CHECK(click("power/menu"));
    CHECK_EQ(bar->controls().size(), size_t(4));
    CHECK(click("power/off"));
    CHECK(done.empty());
    CHECK_EQ(bar->hint(), "한 번 더 누르면 종료");
    CHECK(click("power/reboot")); // another question
    CHECK(done.empty());
    bar->setOpen(false); // which takes the question with it
    CHECK_EQ(bar->hint(), "");
    bar->setOpen(true);
    CHECK(click("power/reboot"));
    CHECK(done.empty());
    CHECK(click("power/reboot"));
    CHECK(done == std::vector{PowerAction::Reboot});
    CHECK(!bar->isOpen());
    bar->setOpen(true);
    CHECK(click("power/suspend"));
    CHECK_EQ(done.size(), size_t(2));
}

// ---- Media ----

TEST(media_card_shows_what_plays) {
    using os_services::MediaPlayer;
    MediaPlayer player;
    player.title = "밤편지";
    CHECK(playerToShow(nullptr, true) == nullptr);
    CHECK(playerToShow(&player, true) == nullptr); // stopped
    player.status = MediaPlayer::Status::Paused;
    CHECK(playerToShow(&player, false) == nullptr); // nothing plays
    CHECK(playerToShow(&player, true) == &player);  // paused from here
    player.status = MediaPlayer::Status::Playing;
    CHECK(playerToShow(&player, false) == &player);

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
    options.startsAtDesktop = true;
    options.leaveDuration = 60ms;
    options.onEngaged = [&] { if (events.empty() || events.back() != "engaged") events.push_back("engaged"); };
    options.onLeaving = [&] { events.push_back("leaving"); left = std::chrono::steady_clock::now(); };
    options.onUnlocked = [&] { events.push_back("unlocked"); took = std::chrono::steady_clock::now() - left; };
    auto controller = LockScreenController::create(loop, std::move(options));
    controller->enter();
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

TEST(the_capsule_opens_when_it_is_needed) {
    Screen screen;
    const auto find = [&](std::string_view name) {
        const auto all = screen.controller->controls();
        return std::any_of(all.begin(), all.end(), [&](const auto &control) { return control.first == name; });
    };
    CHECK(find("hint") && find("person") && !find("submit"));
    screen.controller->handleKey(press(XKB_KEY_Shift_L));
    CHECK(!find("submit"));
    screen.enter(); // any key
    CHECK(find("submit") && !find("hint"));
    screen.type("ab");
    screen.controller->handleKey(press(XKB_KEY_BackSpace));
    screen.controller->handleKey(press(XKB_KEY_BackSpace));
    CHECK(find("submit")); // empty, but somebody is typing
    screen.type("ab");
    screen.controller->handleKey(press(XKB_KEY_Escape));
    CHECK(find("hint") && !find("submit"));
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
    CHECK(screen.state().time.size() == 4 || screen.state().time.size() == 5);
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

int main(int argc, char **argv) {
    return check::runAll(argc, argv);
}
