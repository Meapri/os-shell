#include "audio_outputs.hpp"

#include <sys/epoll.h>

namespace os_shell::menus {

using namespace os_services;

namespace {
// Numbers with a decimal comma would not be JSON
ProcessOptions plain() { return {.env = {"LC_ALL=C.UTF-8"}, .cwd = {}, .timeoutMs = 3000}; }
} // namespace

AudioOutputs::AudioOutputs(uiui::wayland::EventLoop &loop)
    : watch_(loop.watch(reactor_.fd(), EPOLLIN, [this](uint32_t) { reactor_.dispatch(); })) {}

void AudioOutputs::read(std::function<void(std::vector<DetailRow>)> reply) {
    const unsigned generation = ++generation_;
    processes_.run({"pactl", "get-default-sink"}, [this, generation, reply = std::move(reply)](const ProcessResult &name) {
        if (generation != generation_) return;
        processes_.run({"pactl", "-f", "json", "list", "sinks"}, [this, generation, reply, name = name.out](const ProcessResult &sinks) {
            if (generation == generation_) reply(sinks.ok() ? audioRows(sinks.out, name) : std::vector<DetailRow>{});
        }, plain());
    }, plain());
}

void AudioOutputs::select(const std::string &sink, std::function<void(bool)> reply) {
    processes_.run({"pactl", "set-default-sink", sink}, [reply = std::move(reply)](const ProcessResult &result) {
        reply(result.ok());
    }, plain());
}

} // namespace os_shell::menus
