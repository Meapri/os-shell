// os-shell-agent-harness [--dark]   the two agent panels on the real services, driven by commands on stdin:
//
//   quick [PROMPT] | hub [TASK] | quick-hide | hub-hide | light | dark | ask PROMPT | snapshot | stats | quit
#include "os_shell/agent/agent_hub_panel.hpp"
#include "os_shell/agent/quick_agent_panel.hpp"

#include <sys/epoll.h>
#include <unistd.h>

#include <cstdio>
#include <sstream>
#include <string_view>

using namespace os_shell;
using uiui::wayland::EventLoop;

int main(int argc, char **argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string error;
    const auto app = uiui::wayland::WaylandApp::connect(&error);
    const auto device = uiui::wayland::IprVulkanSurfaceBackend::createDevice();
    if (!app || !device) {
        std::printf("no %s: %s\n", app ? "Vulkan device" : "connection", error.c_str());
        return 1;
    }
    os_services::HyprlandService hypr;
    os_services::AgentService agent;
    os_services::ScreencopyService screencopy;
    std::vector<std::unique_ptr<EventLoop::Watch>> watches;
    for (os_services::Service *service : std::initializer_list<os_services::Service *>{&hypr, &agent, &screencopy}) {
        watches.push_back(app->loop().watch(service->fd(), EPOLLIN, [service](uint32_t) { service->dispatch(); }));
    }
    hypr.start();
    agent.start();

    ShellContext context{*app, device, {}, {}};
    context.services.hypr = &hypr;
    context.services.agent = &agent;
    context.services.screencopy = &screencopy;
    auto quick = std::make_unique<QuickAgentPanel>(context);
    auto hub = std::make_unique<AgentHubPanel>(context);
    context.actions.openQuickAgent = [&](const std::string &prompt) { quick->openWithPrompt(prompt); };
    context.actions.openAgentHub = [&](const std::string &task) { hub->openTask(task); };
    const auto setLight = [&](bool light) {
        quick->setAppearance(light);
        hub->setAppearance(light);
    };
    if (argc > 1 && std::string_view(argv[1]) == "--dark") {
        setLight(false);
    }

    const auto command = [&](const std::string &line) {
        std::istringstream words(line);
        std::string verb;
        std::string rest;
        words >> verb;
        std::getline(words >> std::ws, rest);
        if (verb == "quick") {
            quick->openWithPrompt(rest);
        } else if (verb == "hub") {
            hub->openTask(rest);
        } else if (verb == "quick-hide") {
            quick->hide();
        } else if (verb == "hub-hide") {
            hub->hide();
        } else if (verb == "light" || verb == "dark") {
            setLight(verb == "light");
        } else if (verb == "ask") {
            os_services::AgentAsk ask;
            ask.prompt = rest;
            agent.ask(ask, [](bool ok, const std::string &id) {
                std::printf("asked ok=%d %s\n", ok, id.c_str());
            });
        } else if (verb == "snapshot") {
            const auto q = quick->snapshot();
            std::printf(
                "quick visible=%d onscreen=%d online=%d deep=%d expanded=%d engine=%s window=%d selection=%d "
                "clipboard=%d screenshot=%d text=[%s] preedit=[%s] task=[%s] activity=[%s] notice=[%s] bytes=%zu\n",
                q.visible, q.onScreen, q.online, q.deep, q.expanded, q.engine.c_str(), q.window, q.selection,
                q.clipboard, q.screenshot, q.text.c_str(), q.preedit.c_str(), q.taskId.c_str(),
                q.activity.c_str(), q.notice.c_str(), q.answer.size()
            );
            const auto h = hub->snapshot();
            const auto *shown = agent.task(h.taskId);
            std::printf(
                "hub visible=%d onscreen=%d rows=%zu preview=%d previewframes=%llu text=[%s] preedit=[%s] "
                "task=[%s] status=%s bytes=%zu spaces=",
                h.visible, h.onScreen, h.rows, h.previewSpace,
                static_cast<unsigned long long>(h.previewFrames), h.text.c_str(), h.preedit.c_str(),
                h.taskId.c_str(), shown ? shown->status.c_str() : "", h.answer.size()
            );
            for (const int space : h.spaces) {
                std::printf("%d,", space);
            }
            std::printf("\n");
        } else if (verb == "stats") {
            std::printf(
                "stats quick=%llu hub=%llu wakeups=%llu busy=%llu requested=%llu received=%llu capturing=%d "
                "connected=%d\n",
                static_cast<unsigned long long>(quick->snapshot().presents),
                static_cast<unsigned long long>(hub->snapshot().presents),
                static_cast<unsigned long long>(app->loop().stats().wakeups),
                static_cast<unsigned long long>(app->loop().stats().busyPasses),
                static_cast<unsigned long long>(screencopy.framesRequested()),
                static_cast<unsigned long long>(screencopy.framesReceived()),
                screencopy.previewVisible(),
                screencopy.connected()
            );
        } else if (verb == "quit") {
            app->quit(0);
        } else {
            std::printf("unknown command %s\n", line.c_str());
        }
    };
    std::string input;
    const auto console = app->loop().watch(STDIN_FILENO, EPOLLIN, [&](uint32_t) {
        char buffer[4096];
        const ssize_t size = read(STDIN_FILENO, buffer, sizeof(buffer));
        if (size <= 0) {
            app->quit(0);
            return;
        }
        input.append(buffer, size_t(size));
        for (size_t end; (end = input.find('\n')) != std::string::npos;) {
            const auto line = input.substr(0, end);
            input.erase(0, end + 1);
            command(line);
        }
    });
    const int code = app->run();
    quick->shutdown();
    hub->shutdown();
    std::printf("after shutdown capturing=%d\n", screencopy.previewVisible());
    quick.reset();
    hub.reset();
    std::printf("exit %d\n", code);
    return code;
}
