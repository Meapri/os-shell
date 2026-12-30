// The real os-agentd, with its own HOME, config, state and socket, and a scripted engine
#pragma once

#include "check.hpp"

#include "os_services/os_services.hpp"
#include "os_services/paths.hpp"

struct Agentd final : os_services::Service {
    check::TempDir tmp;
    os_services::Reactor reactor;
    os_services::ProcessRunner runner{reactor};
    int process = 0;
    const char* name() const override { return "daemon"; }
    int fd() const override { return reactor.fd(); }
    void dispatch() override { reactor.dispatch(); }

    static std::string program() { return os_services::paths::localBin() + "/os-agentd"; }
    std::string socket() const { return tmp.path + "/run/os-agentd.sock"; }

    Agentd() {
        const std::string engine = "{\"bin\":\"" OS_SERVICES_TEST_DIR "/fake_claude.sh\"}";
        tmp.write("config/os-agent/config.json", "{\"defaultEngine\":\"claude\",\"engines\":{\"claude\":" + engine + "}}");
        std::filesystem::create_directories(tmp.path + "/run");
        std::filesystem::permissions(tmp.path + "/run", std::filesystem::perms::owner_all);
    }
    void start() {
        os_services::ProcessOptions o;
        o.env = {"HOME=" + tmp.path, "XDG_CONFIG_HOME=" + tmp.path + "/config", "XDG_STATE_HOME=" + tmp.path + "/state",
                 "XDG_RUNTIME_DIR=" + tmp.path + "/run", "WAYLAND_DISPLAY=none", "HYPRLAND_INSTANCE_SIGNATURE=none",
                 "DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent"};
        process = runner.run({"python3", program()}, [](const os_services::ProcessResult& r) {
            if (r.err.find("Traceback") != std::string::npos) std::cerr << r.err;
        }, o);
    }
};
