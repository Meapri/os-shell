# os-lock

The lock screen of the session: clock, status, media, password field and power buttons on the desktop's silk wallpaper, on every monitor. `os-lock` holds the lock (`ext-session-lock-v1`), `libos_lock_ui.a` has the view controller and the PAM worker, and `os-lock-preview` shows the same screen in a plain window.

Super+L, the session menu and the Settings app start `~/.local/bin/os-lock`. The latter two fall back to `hyprlock` when it is missing or cannot lock.

```sh
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
build/os-lock-preview            # the password is "lumen"; power buttons only print
cmake --install build --prefix ~/.local
```

Needs a finished build of `uiui-linux`; configuring stops while its archives are missing.

## os-lock

- Only the right password opens the session. If `os-lock` dies, the compositor keeps it locked; signals that would end it are ignored.
- Exit status 0: unlocked, or another `os-lock` is running (`$XDG_RUNTIME_DIR/os-lock.lock`). 1: the session could not be locked, or the compositor ended the lock or the connection. 2: unknown arguments.
- `--light`, `--dark`: instead of following the desktop.
- `--mock-password TEXT`, and with it `--stats`: for automated tests in a private compositor only. Everyone can read the password in the process list.
- Do not start it on the desktop to try something. Use the preview, or the test below.

## Using the view controller

CMake target `OsShell::LockUi`, header `lock_screen_controller.hpp`:

```cpp
LockServices services(app->loop());
services.start();
auto controller = LockScreenController::create(app->loop(), {
    .system = &services.system, .mpris = &services.mpris,
    .auth = std::make_unique<PamAuthBackend>(),
    .onUnlocked = [&] { /* SessionLock::unlock(), then quit */ }});
host->setKeyHandler([=](const wayland::KeyInput &key) { return controller->handleKey(key); });
```

One controller per surface. It follows light and dark by itself, and calls `onUnlocked` 0.32 s after the right password, also when its surface gets no frames.

## PAM

- Service `hyprlock`, or `login` if there is no such file.
- Hyprlock's file has only an `auth` line. `pam_acct_mgmt` on it would apply `/etc/pam.d/other`, which denies everyone: the right password would never unlock. Account rules are then taken from `login` (`PamAuthBackend::accountService()`).
- `pam_faillock` locks the account after three failures by default. Its message is shown under the field. `os-lock-preview --pam` counts, too.
- The password is in one locked page that is left out of core dumps, and is wiped when it is cleared, moved over, destroyed, and as soon as `pam_authenticate` returns. A unit test searches the process's memory for leftovers.

## Tests

`tests/e2e.sh build/os-lock-preview OUTDIR [SCENE...]` runs `minute idle pictures unlock controls motion`, each in its own bubblewrap sandbox with a private headless Hyprland; see `tests/sandbox.sh`. The live session is never involved. The unit tests run libpam for real, but only with configurations in a scratch directory.

`tests/e2e/lock-session.sh [OS_LOCK] [OUTDIR] [SCENE...]` locks and unlocks for real, in the same kind of sandbox: `session` (mock password, hanul-ime, a second monitor), `pam` (as Super+L starts it, with a private `/etc/pam.d`) and `ends` (refused, killed, compositor gone).
