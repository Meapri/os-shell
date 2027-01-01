// The parts without a window: the inputs.lua patcher, the command line, the single-instance socket.
#include "BluetoothSound.h"
#include "GlassTint.h"
#include "InputsConfig.h"
#include "LumenIdScan.h"
#include "Options.h"
#include "SingleInstance.h"
#include "WindowButtons.h"
#include "os_services/paths.hpp"
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <set>
#include <thread>
#include <utility>

namespace {
int failures = 0, checks = 0;

#define CHECK(...)                                                                          \
    do {                                                                                    \
        ++checks;                                                                           \
        if (!(__VA_ARGS__)) {                                                               \
            ++failures;                                                                     \
            std::cerr << __FILE__ << ":" << __LINE__ << ": " << #__VA_ARGS__ << "\n";       \
        }                                                                                   \
    } while (0)

const std::string kSource = R"(-- Input configuration
local POINTER_SPEED  = 1.25 -- cursor speed   (slower 1.0  / faster 1.5)
local SCROLL_SPEED   = 1.0  -- scroll speed

hl.config({
    input = {
        kb_options = "korean:ralt_hangul", -- 한글
        repeat_delay = 250,
        repeat_rate = 31,
        -- repeat_rate = 99,
        touchpad = {
            tap_and_drag = false, -- true delays every tap's release
            drag_3fg = 1,         -- true macOS 3-finger drag
            tap_and_drag_lock = true,
        },
    },
})
local function curve(x) return x * POINTER_SPEED end
)";

struct TempDir {
    std::string path;
    TempDir() {
        char name[] = "/tmp/os-settings-test-XXXXXX";
        path = mkdtemp(name);
    }
    ~TempDir() { std::filesystem::remove_all(path); }
};

std::string replaced(std::string text, const std::string &from, const std::string &to) {
    const auto at = text.find(from);
    return at == text.npos ? "" : text.replace(at, from.size(), to);
}

void parsesInputs() {
    const auto config = InputsConfig::parse(kSource);
    CHECK(config.pointerSpeed == 1.25);
    CHECK(config.scrollSpeed == 1.0);
    CHECK(config.repeatDelay == 250);
    CHECK(config.repeatRate == 31);
    CHECK(config.tapAndDrag == false);
    CHECK(config.drag3fg == true);
    CHECK(InputsConfig::parse("") == InputsConfig{});
    CHECK(InputsConfig::parse("  repeat_delay=300").repeatDelay == 300);
    CHECK(InputsConfig::parse("  repeat_delay = 300\r\n").repeatDelay == 300);
    // Not a plain value, or not for certain
    CHECK(!InputsConfig::parse("repeat_delay = 250 * 2,").repeatDelay);
    CHECK(!InputsConfig::parse("repeat_delay = delay,").repeatDelay);
    CHECK(!InputsConfig::parse("repeat_delay = 250,\nrepeat_delay = 300,").repeatDelay);
    CHECK(!InputsConfig::parse("-- repeat_delay = 250,").repeatDelay);
    CHECK(!InputsConfig::parse("my_repeat_delay = 250,").repeatDelay);
    CHECK(!InputsConfig::parse("repeat_delay_ms = 250,").repeatDelay);
    CHECK(!InputsConfig::parse("POINTER_SPEED = 1.5").pointerSpeed);
    CHECK(!InputsConfig::parse("tap_and_drag = truely,").tapAndDrag);
    CHECK(!InputsConfig::parse("repeat_delay = 99999999999999,").repeatDelay);
}

void patchesInputs() {
    // Only the value changes, byte for byte
    CHECK(patchInputs(kSource, InputKey::PointerSpeed, "1.40") == replaced(kSource, "= 1.25 --", "= 1.40 --"));
    CHECK(patchInputs(kSource, InputKey::ScrollSpeed, "0.85") == replaced(kSource, "= 1.0  --", "= 0.85  --"));
    CHECK(patchInputs(kSource, InputKey::RepeatDelay, "500") == replaced(kSource, "delay = 250", "delay = 500"));
    CHECK(patchInputs(kSource, InputKey::RepeatRate, "40") == replaced(kSource, "rate = 31", "rate = 40"));
    CHECK(patchInputs(kSource, InputKey::TapAndDrag, "true") == replaced(kSource, "drag = false", "drag = true"));
    CHECK(patchInputs(kSource, InputKey::Drag3fg, "0") == replaced(kSource, "3fg = 1", "3fg = 0"));
    CHECK(patchInputs(kSource, InputKey::RepeatRate, "31") == kSource);
    // There and back
    const auto there = patchInputs(kSource, InputKey::TapAndDrag, "true");
    CHECK(there && InputsConfig::parse(*there).tapAndDrag == true);
    CHECK(there && patchInputs(*there, InputKey::TapAndDrag, "false") == kSource);
    // Nothing that is not a value of this kind gets into the file
    CHECK(!patchInputs(kSource, InputKey::RepeatDelay, "fast"));
    CHECK(!patchInputs(kSource, InputKey::RepeatDelay, "1.5"));
    CHECK(!patchInputs(kSource, InputKey::RepeatDelay, ""));
    CHECK(!patchInputs(kSource, InputKey::RepeatDelay, "1, x = 2"));
    CHECK(!patchInputs(kSource, InputKey::RepeatDelay, "1 -- "));
    CHECK(!patchInputs(kSource, InputKey::TapAndDrag, "1"));
    CHECK(!patchInputs("a = 1", InputKey::RepeatDelay, "300"));
}

void writesInputs() {
    TempDir dir;
    const auto real = dir.path + "/dotfiles.lua", link = dir.path + "/inputs.lua";
    CHECK(writeInput(link, InputKey::RepeatRate, "40") == InputsWrite::NoFile);
    CHECK(os_services::writeFileAtomic(real, kSource));
    chmod(real.c_str(), 0600);
    std::filesystem::create_symlink(real, link);
    CHECK(writeInput(link, InputKey::RepeatRate, "31") == InputsWrite::Unchanged);
    CHECK(writeInput(link, InputKey::RepeatRate, "40") == InputsWrite::Written);
    CHECK(os_services::readFile(real) == replaced(kSource, "rate = 31", "rate = 40"));
    CHECK(std::filesystem::is_symlink(link));
    struct stat info{};
    CHECK(stat(real.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600);
    CHECK(writeInput(link, InputKey::RepeatRate, "x") == InputsWrite::KeyNotFound);
    CHECK(std::distance(std::filesystem::directory_iterator(dir.path), {}) == 2); // no temporary file left

    // The path follows the environment
    setenv("HOME", dir.path.c_str(), 1);
    unsetenv("XDG_CONFIG_HOME");
    CHECK(inputsConfigPath() == dir.path + "/.config/hypr/config/inputs.lua");
    setenv("XDG_CONFIG_HOME", "/elsewhere", 1);
    CHECK(inputsConfigPath() == "/elsewhere/hypr/config/inputs.lua");
    unsetenv("XDG_CONFIG_HOME");
}

void routesSections() {
    for (size_t index = 0; index < kSections.size(); ++index) {
        CHECK(size_t(kSections[index].section) == index);
        CHECK(parseSection(std::to_string(index)) == (index < 7 ? std::optional(kSections[index].section) : std::nullopt));
        CHECK(parseSection(kSections[index].id) == kSections[index].section);
    }
    // The ids and numbers that others call it with
    static constexpr const char *ids[]{"appearance", "network", "sound", "input", "windows", "agent", "power"};
    for (size_t index = 0; index < 7; ++index) CHECK(parseSection(ids[index]) == parseSection(std::to_string(index)));
    CHECK(parseSection("display") == Section::Display);
    for (const char *bad : {"", "7", "-1", "00", "Agent", "agents", " 1"}) CHECK(!parseSection(bad));
    // The arrow keys follow the list, and reach every section once
    CHECK(sectionAfter(Section::Display, -1) == Section::About);
    CHECK(sectionAfter(Section::About, 1) == Section::Display);
    CHECK(sectionAfter(Section::Sound, 1) == Section::Trackpad);
    CHECK(sectionAfter(Section::Trackpad, -1) == Section::Sound);
    std::set<Section> seen;
    Section at = Section::Display;
    for (size_t index = 0; index < kSections.size(); ++index) seen.insert(std::exchange(at, sectionAfter(at, 1)));
    CHECK(seen.size() == kSections.size() && at == Section::Display);
}

void namesTheMachine() {
    CHECK(shortModelName("HP OmniBook 5 Laptop 14-mh0xxx\n") == "OmniBook 5");
    CHECK(shortModelName("  XPS 13 9340 ") == "XPS 13 9340");
    CHECK(shortModelName("Laptop") == "Laptop");
    CHECK(shortModelName("").empty() && shortModelName(" \n").empty());
}

void parsesOptions() {
    std::string error;
    const auto parse = [&error](std::initializer_list<const char *> arguments) {
        std::vector<const char *> argv{"os-settings"};
        argv.insert(argv.end(), arguments);
        return Options::parse(int(argv.size()), argv.data(), error);
    };
    const auto none = parse({});
    CHECK(none && !none->dark && !none->section && !none->toggle && !none->stats);
    const auto all = parse({"--dark", "--section", "4", "--toggle", "--stats"});
    CHECK(all && all->dark == true && all->section == Section::Windows && all->toggle && all->stats);
    CHECK(parse({"--section=agent"})->section == Section::Agent);
    CHECK(parse({"--dark", "--light"})->dark == false);
    CHECK(!parse({"--section", "9"}) && error.find("'9'") != error.npos);
    CHECK(!parse({"--section"}));
    CHECK(!parse({"--sections"}) && error.find("--sections") != error.npos);
}

void parsesCommands() {
    using Kind = InstanceCommand::Kind;
    for (const auto &command : {InstanceCommand{Kind::Show, {}}, InstanceCommand{Kind::Show, Section::Keyboard},
                                InstanceCommand{Kind::Quit, {}}, InstanceCommand{Kind::Ping, {}}}) {
        CHECK(InstanceCommand::parse(command.line()) == command);
    }
    CHECK(InstanceCommand::parse("show 5\r")->section == Section::Agent);
    for (const char *bad : {"", "show nowhere", "quitter", "rm -rf"}) CHECK(!InstanceCommand::parse(bad));
}

void sharesOneInstance() {
    using Kind = InstanceCommand::Kind;
    using Result = SingleInstance::Result;
    TempDir dir;
    const auto path = dir.path + "/os-settings.sock";
    CHECK(!SingleInstance::send(path, "ping"));

    std::vector<InstanceCommand> received;
    auto first = std::make_unique<SingleInstance>(path);
    CHECK(first->acquire({Kind::Quit, {}}) == Result::Primary); // --toggle without a window opens one
    first->onCommand = [&](const InstanceCommand &command) { received.push_back(command); };
    std::atomic<bool> stop{false};
    std::thread loop([&] {
        while (!stop) {
            pollfd ready{first->fd(), POLLIN, 0};
            if (poll(&ready, 1, 20) > 0) first->dispatch();
        }
    });
    SingleInstance second(path);
    CHECK(second.acquire({Kind::Show, Section::Agent}) == Result::Delivered);
    CHECK(second.acquire({Kind::Show, {}}) == Result::Delivered);
    CHECK(SingleInstance::send(path, "ping") == "ok " + std::to_string(getpid()));
    CHECK(SingleInstance::send(path, "nonsense")->starts_with("error"));
    CHECK(SingleInstance::send(path, std::string(4000, 'x')).has_value()); // cut off, not kept
    CHECK(second.acquire({Kind::Quit, {}}) == Result::Delivered);
    stop = true;
    loop.join();
    CHECK(received == std::vector<InstanceCommand>{{Kind::Show, Section::Agent}, {Kind::Show, {}}, {Kind::Quit, {}}});

    first.reset();
    CHECK(!os_services::fileExists(path));
    CHECK(second.acquire({Kind::Show, {}}) == Result::Primary);

    // A crash leaves the socket behind
    const auto stale = dir.path + "/stale.sock";
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strcpy(address.sun_path, stale.c_str());
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) == 0);
    close(fd);
    CHECK(os_services::fileExists(stale));
    SingleInstance third(stale);
    CHECK(third.acquire({Kind::Show, {}}) == Result::Primary);

    // One that leaves while a launch waits for its answer: that launch opens the next window, and keeps its socket
    const auto leaving = dir.path + "/leaving.sock";
    auto old = std::make_unique<SingleInstance>(leaving);
    CHECK(old->acquire({Kind::Show, {}}) == Result::Primary);
    SingleInstance next(leaving);
    std::atomic<int> outcome{-1};
    std::thread launch([&] { outcome = int(next.acquire({Kind::Show, {}})); });
    pollfd waiting{old->fd(), POLLIN, 0};
    CHECK(poll(&waiting, 1, 2000) == 1);
    old->close();
    launch.join();
    CHECK(outcome == int(Result::Primary));
    old.reset();
    CHECK(os_services::fileExists(leaving));

    // The same when the launch came first to the path
    SingleInstance late(leaving);
    std::filesystem::remove(leaving);
    CHECK(late.acquire({Kind::Show, {}}) == Result::Primary);
    next.close();
    CHECK(os_services::fileExists(leaving));
    late.close();
    late.close();
    CHECK(!os_services::fileExists(leaving));

    // One that hangs holds nobody up for longer than asked, not even with its queue full
    const auto hung = dir.path + "/hung.sock";
    SingleInstance hanging(hung);
    CHECK(hanging.acquire({Kind::Show, {}}) == Result::Primary);
    const auto started = std::chrono::steady_clock::now();
    std::vector<int> queue;
    std::strcpy(address.sun_path, hung.c_str());
    for (int i = 0; i < 32; ++i) {
        queue.push_back(socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0));
        if (connect(queue.back(), reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0) break;
    }
    CHECK(queue.size() < 32);
    CHECK(SingleInstance::send(hung, "ping", 100) == "");
    CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(1));
    for (const int client : queue) close(client);

    // The default path follows the environment
    setenv("XDG_RUNTIME_DIR", dir.path.c_str(), 1);
    CHECK(SingleInstance().path() == path);

    // Two launches at once: one window
    const auto raced = dir.path + "/race.sock";
    std::vector<std::unique_ptr<SingleInstance>> racers;
    for (int i = 0; i < 6; ++i) racers.push_back(std::make_unique<SingleInstance>(raced));
    std::atomic<int> primaries{0}, delivered{0}, finished{0};
    std::vector<std::thread> threads;
    for (auto &racer : racers) {
        threads.emplace_back([&, instance = racer.get()] {
            const auto result = instance->acquire({Kind::Show, {}});
            primaries += result == Result::Primary;
            delivered += result == Result::Delivered;
            ++finished;
            while (result == Result::Primary && finished < 6) {
                pollfd ready{instance->fd(), POLLIN, 0};
                if (poll(&ready, 1, 10) > 0) instance->dispatch();
            }
        });
    }
    for (auto &thread : threads) thread.join();
    CHECK(primaries == 1);
    CHECK(delivered == 5);
}

void readsLumenId() {
    using Phase = LumenIdScan::Phase;
    using Kind = LumenIdScan::Kind;
    CHECK(decodeBase64("Zm9vYg==") == std::vector<uint8_t>{'f', 'o', 'o', 'b'});
    CHECK(decodeBase64("//79") == std::vector<uint8_t>{255, 254, 253});
    CHECK(decodeBase64("") == std::vector<uint8_t>{});
    CHECK(!decodeBase64("abc") && !decodeBase64("ab*=") && !decodeBase64("===="));

    CHECK(nextLumenIdLabel({}) == "기본 얼굴");
    CHECK(nextLumenIdLabel({{"a", "기본 얼굴"}}) == "추가 얼굴 1");
    CHECK(nextLumenIdLabel({{"a", "기본 얼굴"}, {"b", "추가 얼굴 1"}, {"c", "추가 얼굴 3"}}) == "추가 얼굴 2");
    CHECK(nextLumenIdLabel({{"b", "추가 얼굴 1"}}) == "기본 얼굴");
    CHECK(LumenIdProfile{"a", "", 0, 5}.summary() == "얼굴 샘플 5개");
    CHECK(LumenIdProfile{"a", "", 1798600000, 5}.summary().find("2026년 12월 30일 등록") == 0);

    auto scan = LumenIdScan::begin(Kind::Enroll);
    CHECK(scan.phase == Phase::Authorizing && scan.running());
    CHECK(!scan.take("not json") && !scan.take("[1]") && !scan.take(R"({"event":"later"})"));
    CHECK(scan.take(R"({"event":"progress","step":1,"total":5,"message":"왼쪽"})"));
    CHECK(scan.phase == Phase::Scanning && scan.step == 1 && scan.message == "왼쪽");
    const std::string pixels(344, 'A'); // 256 zeros take 344 characters
    const auto frame = [](const std::string &rest) { return R"({"event":"frame","step":2,"total":5,"message":"오른쪽",)" + rest + "}"; };
    CHECK(scan.take(frame(R"("detected":true,"cx":0.4,"cy":0.6,"size":0.5,"state":"turn","previewSide":16,"preview":")" +
                          pixels.substr(0, 342) + "==\"")));
    CHECK(scan.step == 2 && scan.face && scan.face->cx == 0.4 && scan.good && scan.preview.size() == 256 && scan.previewSide == 16);
    // A picture that is not as large as it says is left out, and the last one stays
    CHECK(scan.take(frame(R"("detected":false,"state":"no_face","previewSide":96,"preview":"AAAA")")));
    CHECK(!scan.face && !scan.good && scan.previewSide == 16);
    CHECK(scan.take(frame(R"("detected":true,"cx":9,"cy":-3,"size":0.5,"state":"too_far")")));
    CHECK(scan.face->cx == 1 && scan.face->cy == 0 && !scan.good);
    CHECK(scan.take(R"({"event":"frame","step":99,"total":99})") && scan.step == 12 && scan.total == 12);

    auto done = scan;
    CHECK(done.take(R"({"event":"enrolled","samples":5})"));
    CHECK(done.phase == Phase::Done && done.step == done.total && done.preview.empty() && !done.running());
    done.ended(0, ""); // what comes after the end changes nothing
    CHECK(done.phase == Phase::Done && !done.take(R"({"event":"error"})"));

    auto lost = scan;
    CHECK(lost.take(R"({"event":"error","reason":"timeout","detail":"incomplete"})"));
    CHECK(lost.phase == Phase::Failed && lost.message == "끝까지 등록하지 못했어요");
    scan.ended(1, "gone\n");
    CHECK(scan.phase == Phase::Failed && scan.detail == "gone" && scan.preview.empty());
    auto refused = LumenIdScan::begin(Kind::Enroll);
    refused.ended(126, "Error executing command as another user: Request dismissed");
    CHECK(refused.phase == Phase::Failed && refused.message == "관리자 인증을 하지 않았어요");
    auto offline = LumenIdScan::begin(Kind::Enroll);
    CHECK(offline.take(R"({"ok":false,"error":"daemon_unavailable"})") && offline.phase == Phase::Failed);

    auto test = LumenIdScan::begin(Kind::Test);
    CHECK(test.phase == Phase::Scanning && test.take(R"({"event":"scanning"})") && test.take(R"({"event":"face_detected"})"));
    CHECK(test.take(R"({"event":"matched","score":0.8349,"elapsedMs":412})"));
    CHECK(test.phase == Phase::Done && test.detail == "일치도 83% · 412 ms");
}

void readsBluetoothSound() {
    const auto card = [](const std::string &active, const std::string &profiles) {
        return R"([{"name":"alsa_card.x","properties":{"device.api":"alsa"},"profiles":{"HiFi":{"priority":9}},"active_profile":"HiFi"},
                   {"name":"bluez_card.A","properties":{"api.bluez5.address":"AA:BB"},"active_profile":")" + active +
               R"(","profiles":{)" + profiles + "}}]";
    };
    const auto profile = [](const std::string &name, int priority, const std::string &codec, bool available = true) {
        return "\"" + name + R"(":{"description":"설명 (codec )" + codec + R"j()","priority":)j" + std::to_string(priority) +
               R"(,"available":)" + (available ? "true}" : "false}");
    };
    const std::string many = profile("off", 0, "") + "," + profile("audio-gateway", 256, "") + "," +
        profile("headset-head-unit", 5, "LC3-SWB") + "," + profile("headset-head-unit-cvsd", 2, "CVSD") + "," +
        profile("a2dp-sink-sbc", 140, "SBC") + "," + profile("a2dp-sink-sbc_xq", 139, "SBC-XQ") + "," +
        profile("a2dp-sink-aptx_hd", 150, "aptX HD") + "," + profile("a2dp-sink", 151, "LDAC") + "," +
        profile("bap-duplex", 535, "LC3") + "," + profile("bap-source", 534, "LC3") + "," + profile("a2dp-sink-aac", 149, "AAC", false);

    auto sounds = parseBluetoothSound(card("a2dp-sink", many));
    CHECK(sounds.size() == 1 && sounds[0].card == "bluez_card.A" && sounds[0].address == "AA:BB");
    std::vector<std::string> names;
    for (const auto &codec : sounds[0].codecs) names.push_back(codec.name);
    CHECK(names == std::vector<std::string>{"LE Audio (LC3)", "LDAC", "aptX HD", "SBC", "SBC-XQ", "핸즈프리"});
    CHECK(sounds[0].active() && sounds[0].active()->name == "LDAC" && sounds[0].active()->profile == "a2dp-sink");
    CHECK(sounds[0].codecs.back().call && sounds[0].codecs.back().profile == "headset-head-unit");

    // Another codec of calls is still hands-free
    sounds = parseBluetoothSound(card("headset-head-unit-cvsd", many));
    CHECK(sounds[0].active() && sounds[0].active()->call && sounds[0].active()->profile == "headset-head-unit-cvsd");
    CHECK(sounds[0].codecs.size() == 6);
    CHECK(!parseBluetoothSound(card("off", many))[0].active());

    // The best profile only says what it is in its description, where one label can begin another
    for (const auto &[label, name] : {std::pair{"aptX", "aptX"}, {"aptX HD", "aptX HD"}, {"aptX-LL", "aptX LL"},
                                      {"SBC-XQ", "SBC-XQ"}, {"SBC", "SBC"}, {"Opus", "Opus"}, {"Opus 05", "Opus 05"}, {"?", "기본 코덱"}}) {
        CHECK(parseBluetoothSound(card("off", profile("a2dp-sink", 1, label)))[0].codecs[0].name == name);
    }
    CHECK(parseBluetoothSound(card("off", profile("a2dp-sink-new_one", 1, "New")))[0].codecs[0].name == "new_one");
    CHECK(parseBluetoothSound(card("off", profile("audio-gateway", 1, ""))).empty()); // a phone
    CHECK(parseBluetoothSound("").empty() && parseBluetoothSound("[]").empty() && parseBluetoothSound("{\"a\":1}").empty());
}

void movesWindowButtons() {
    CHECK(buttonLayout("right") == ":minimize,maximize,close" && buttonLayout("left") == "close,minimize,maximize:");
    CHECK(withButtonLayout("[Settings]\ngtk-theme-name=a\ngtk-decoration-layout=:\ngtk-xft-rgba=none\n", ":close") ==
          "[Settings]\ngtk-theme-name=a\ngtk-decoration-layout=:close\ngtk-xft-rgba=none\n");
    CHECK(withButtonLayout("[Settings]\n#gtk-decoration-layout=:\ngtk-decoration-layout-x=1", ":close") ==
          "[Settings]\ngtk-decoration-layout=:close\n#gtk-decoration-layout=:\ngtk-decoration-layout-x=1\n");
    CHECK(withButtonLayout("", ":close") == "[Settings]\ngtk-decoration-layout=:close\n");

    TempDir dir;
    const std::string gtk3 = dir.path + "/gtk-3.0/settings.ini", gtk4 = dir.path + "/gtk-4.0/settings.ini", real = dir.path + "/real.ini";
    CHECK(os_services::writeFileAtomic(real, "[Settings]\ngtk-decoration-layout=:\n"));
    std::filesystem::create_directories(dir.path + "/gtk-3.0");
    std::filesystem::create_symlink(real, gtk3);
    CHECK(writeButtonLayout(dir.path, buttonLayout("left")));
    CHECK(os_services::readFile(real) == "[Settings]\ngtk-decoration-layout=close,minimize,maximize:\n");
    CHECK(std::filesystem::is_symlink(gtk3) && os_services::readFile(gtk4) == os_services::readFile(real));
}

void keepsGlassTint() {
    for (const auto &[text, value] : {std::pair{"0.50\n", .5}, {"0.00", 0.}, {"1.00\n", 1.}, {" 0.3 \n", .3}, {"1", 1.}, {".25", .25},
                                      {"1.70", 1.}, {"-0.20", 0.}, {"", .5}, {"\n", .5}, {"abc", .5}, {"0.7x", .5}, {"0,7", .5},
                                      {"0.7 0.8", .5}, {"nan", .5}, {"inf", .5}, {"-inf", .5}, {"1e-1", .5}})
        CHECK(parseGlassTint(text) == value);
    CHECK(glassTintText(.5) == "0.50" && glassTintText(.734) == "0.73" && glassTintText(-0.) == "0.00");
    CHECK(glassTintText(2) == "1.00" && glassTintText(-2) == "0.00" && glassTintText(std::nan("")) == "0.50");

    TempDir dir;
    const std::string folder = dir.path + "/new/state", path = folder + "/glass-tint";
    const char *before = std::getenv("XDG_STATE_HOME");
    const std::string old = before ? before : "";
    setenv("XDG_STATE_HOME", folder.c_str(), 1);
    CHECK(glassTintPath() == path);
    unsetenv("XDG_STATE_HOME");
    CHECK(glassTintPath() == os_services::paths::home() + "/.local/state/glass-tint");
    if (before) setenv("XDG_STATE_HOME", old.c_str(), 1);

    CHECK(readGlassTint(path) == .5); // no file
    CHECK(writeGlassTint(path, .256) && os_services::readFile(path) == "0.26\n" && readGlassTint(path) == .26);
    // Replaced, not written over: a reader that has the old one open keeps all of it
    struct stat first{}, second{};
    CHECK(stat(path.c_str(), &first) == 0);
    std::filesystem::create_hard_link(path, dir.path + "/held");
    CHECK(writeGlassTint(path, 3) && os_services::readFile(path) == "1.00\n" && stat(path.c_str(), &second) == 0);
    CHECK(first.st_ino != second.st_ino && os_services::readFile(dir.path + "/held") == "0.26\n");
    CHECK(std::distance(std::filesystem::directory_iterator(folder), std::filesystem::directory_iterator()) == 1);
    CHECK(!writeGlassTint(path + "/below-a-file", .5));
}

void sendsGlassTint() {
    CHECK(glassTintLua(.5) == "if hl.plugin.lumen_glass then hl.plugin.lumen_glass.configure({ glass_tint = 0.50 }) end");

    std::vector<std::string> calls;
    std::vector<GlassTintSender::Done> running;
    const auto finish = [&] { std::exchange(running, {}).front()(); };
    const auto send = [&](const std::string &lua, GlassTintSender::Done done) {
        calls.push_back(lua);
        running.push_back(std::move(done));
    };
    {
        GlassTintSender sender(send);
        for (int step = 0; step <= 1000; ++step) sender.set(step / 1000.); // a drag, faster than one call
        CHECK(calls == std::vector{glassTintLua(0)} && running.size() == 1);
        finish();
        CHECK(calls == (std::vector{glassTintLua(0), glassTintLua(1)}) && running.size() == 1); // where it came to rest
        finish();
        CHECK(calls.size() == 2 && running.empty());
        sender.set(.999); // the same two decimals
        CHECK(calls.size() == 2);
        // Away and back while a call runs: nothing is left to say
        sender.set(.4);
        sender.set(.6);
        sender.set(.4);
        finish();
        CHECK(calls.size() == 3 && calls.back() == glassTintLua(.4) && running.empty());
        sender.set(.2);
        sender.set(.3);
        CHECK(calls.back() == glassTintLua(.2));
    }
    CHECK(calls.size() == 5 && calls.back() == glassTintLua(.3)); // closed in the middle of it
}
} // namespace

int main() {
    keepsGlassTint();
    sendsGlassTint();
    movesWindowButtons();
    readsBluetoothSound();
    parsesInputs();
    patchesInputs();
    writesInputs();
    routesSections();
    namesTheMachine();
    parsesOptions();
    parsesCommands();
    sharesOneInstance();
    readsLumenId();
    std::cout << checks - failures << " of " << checks << " checks passed\n";
    return failures > 0;
}
