# libos-services

Desktop services for the native shell: C++20, one thread, no polling. Every service has `fd()` and
`dispatch()`; put the fd into an epoll loop, or use `EventLoop`.

```cpp
#include <os_services/os_services.hpp>
using namespace os_services;

EventLoop loop;
HyprlandService hyprland;
DesktopAppsService apps;
apps.ruleLauncher = [&](const DesktopApp& app, const std::vector<std::string>& argv, LaunchMode mode) {
    return hyprland.launch(app, argv, mode); // tiled or as a mini-window
};
hyprland.changed.connect([&] { redrawTaskbar(hyprland.windows()); });
loop.add(hyprland);
loop.add(apps);
hyprland.start();
apps.start();
loop.run();
```

- `NotificationService` and `SniTrayService` own their bus name only with `BusRole::ActiveShell`, and
  even then wait until the running shell gives it up. The default only looks.
- Images are RGBA8, premultiplied unless asked otherwise.
- `ScreencopyService` has no Wayland connection unless something is being captured or the preview is
  visible.

## Build and test

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release && cmake --build build
    ctest --test-dir build -j4

`-DOS_SERVICES_SANITIZE=ON` builds everything with ASan and UBSan. The tests do not touch the desktop:
`bus_tests` have a private bus, `agent_tests` run the installed os-agentd in a sandbox with a scripted
engine, `nested_tests` run in their own Hyprland, which opens silently on Agent Space 99.
`live_smoke` looks at the real session without changing it; `build/tests/live_smoke` prints what it sees.
