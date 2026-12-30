// The parts without a window: the inputs.lua patcher, the command line, the single-instance socket.
#include "InputsConfig.h"
#include "Options.h"
#include "SingleInstance.h"
#include "os_services/paths.hpp"
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <thread>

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
        CHECK(parseSection(std::to_string(index)) == kSections[index].section);
        CHECK(parseSection(kSections[index].id) == kSections[index].section);
    }
    CHECK(parseSection("display") == Section::Appearance);
    for (const char *bad : {"", "7", "-1", "00", "Agent", "agents", " 1"}) CHECK(!parseSection(bad));
    CHECK(sectionAfter(Section::Appearance, -1) == Section::Power);
    CHECK(sectionAfter(Section::Power, 1) == Section::Appearance);
    CHECK(sectionAfter(Section::Sound, 1) == Section::Input);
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
    for (const auto &command : {InstanceCommand{Kind::Show, {}}, InstanceCommand{Kind::Show, Section::Input},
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
} // namespace

int main() {
    parsesInputs();
    patchesInputs();
    writesInputs();
    routesSections();
    parsesOptions();
    parsesCommands();
    sharesOneInstance();
    std::cout << checks - failures << " of " << checks << " checks passed\n";
    return failures > 0;
}
