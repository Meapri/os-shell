# os-lock

The lock screen of the session, on the desktop's silk wallpaper and on every monitor. The time hangs high, in soft round digits; who it is and what opens it wait low, with the silk between them left empty. In the corners, what nobody came for: status, power, and media while something plays. Only the password field is glass, a capsule, and everything that can be pressed is round at its ends. `os-lock` holds the lock (`ext-session-lock-v1`), `libos_lock_ui.a` has the view controller and the PAM worker, and `os-lock-preview` shows the same screen in a plain window.

Super+L and the power button start `/usr/local/bin/os-lock-boot`, the session menu and the Settings app `~/.local/bin/os-lock`. All of them fall back to `hyprlock` when it is missing or cannot lock.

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
- `--before-sleep`: no face is looked for until the machine has slept. Who closes the lid would open the lock again.
- `--mock-password TEXT`, and with it `--stats`: for automated tests in a private compositor only. Everyone can read the password in the process list.
- Do not start it on the desktop to try something. Use the preview, or the test below.

## Boot, sleep and the greeter

`sudo greeter/install-greeter.sh build/os-lock` installs the root-owned part; run it again after every change of `os-lock`, so that the copy in `/usr/local/bin` stays the same as the one in `~/.local/bin`.

- Boot: greetd signs in without a password (`config.toml`, `os-boot-session`), into a Hyprland that is locked from its first moment (`os-user-session`: `--locked-cmd /usr/local/bin/os-lock-boot`). If the lock screen fails, the session stays locked. Do not lock from `hyprland.start` instead: the session is open until `os-lock` is there, and stays open if it does not come.
- `os-lock-boot` starts `os-lock` again when it dies, ten times, and then `hyprlock`. It needs `misc.allow_session_lock_restore = true`.
- Sleep: `os-lock-sleep` (`systemd/os-lock-sleep.service`, a user unit) holds a logind `delay` inhibitor and lets go of it when Hyprland reports the lock. A match that waits for a key ends with sleep, and after ten seconds.
- After logging out: the greeter (`os-greeter-session`, `os-lock --greeter`).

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

One controller per surface. It follows light and dark by itself, and calls `onUnlocked` `leaveDuration` (0.3 s) after the right password, also when its surface gets no frames. `onLeaving` comes at the start of that time, and `onEngaged` when somebody begins to type or a face is recognized.

## Into the desktop

A lock surface is there or gone, nothing in between. So `os-lock` hangs a curtain: the same wallpaper on a click-through overlay panel, below the lock from the first character on (`onEngaged`), because its first frame takes longer than an animation may stand still.

1. The right password: the controls fade in 0.11 s. `revealDesktop prepare` tells `os-shell` to map its bar with nothing on it yet.
2. The lock opens onto the curtain, which looks the same. `revealDesktop`: as on a Pixel, the bar grows out of the middle of the screen as one, its outermost things seen first and the middle of the dock last, and the curtain dissolves over the desktop and its windows in 0.18 s.
3. The lock screen shows the wallpaper from 6 % closer (`os_shell::core::kLockZoom`). The curtain and the shell's wallpaper step back together, without a bounce.

Nothing of it can hold up the way out: without `os-shell`, the layer shell or a drawn curtain (0.15 s at most) the lock opens all the same. `../../tests/e2e/run-integrated.sh OUTDIR unlock` tests it with the real shell, over windows and without, with the bar docked and hidden.

## Lumen ID

`LumenIdPill` is the glyph under the camera, painted by `face_id_painter` as ink on the wallpaper, without any glass: a function of one pose, which springs move from state to state. There is no writing beside it: the password field says that a face will do, too, and the line below it what a click does. It has a timer only while it moves. Hidden, after a timeout or after an unknown face it costs nothing. `os-lock-preview --lumen-id MODE` shows each state, `face-detected` and `matched-hold` to look at.

## PAM

- Service `hyprlock`, or `login` if there is no such file.
- Hyprlock's file has only an `auth` line. `pam_acct_mgmt` on it would apply `/etc/pam.d/other`, which denies everyone: the right password would never unlock. Account rules are then taken from `login` (`PamAuthBackend::accountService()`).
- `pam_faillock` locks the account after three failures by default. Its message is shown under the field. `os-lock-preview --pam` counts, too.
- A face is not a way around `pam_faillock`: before one opens the lock, the auth rules of the service `os-lock-face` are asked (`greeter/os-lock-face.pam`, installed as `/etc/pam.d/os-lock-face`), then the account rules. And after three wrong passwords at one lock, on whichever screens, only the password opens it (`BiometricClient::passwordFailed()`).
- The password is in one locked page that is left out of core dumps, and is wiped when it is cleared, moved over, destroyed, and as soon as `pam_authenticate` returns. A unit test searches the process's memory for leftovers.

## Tests

`tests/e2e.sh build/os-lock-preview OUTDIR [SCENE...]` runs `minute idle pictures unlock controls motion` and `lumen-id lumen-rest lumen-motion` (every state of Lumen ID, what it costs, and its movement; with a file `KEEP_FILMS` in the scene's output directory the recorded frames stay), each in its own bubblewrap sandbox with a private headless Hyprland; see `tests/sandbox.sh`. The live session is never involved. The unit tests run libpam for real, but only with configurations in a scratch directory.

`tests/e2e/lock-session.sh [OS_LOCK] [OUTDIR] [SCENE...]` locks and unlocks for real, in the same kind of sandbox: `session` (mock password, hanul-ime, a second monitor), `pam` (as Super+L starts it, with a private `/etc/pam.d`) and `ends` (refused, killed, compositor gone) and `lumen` (a face opens it, another one does not).
