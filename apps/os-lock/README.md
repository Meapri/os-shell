# os-lock

The lock screen of the session, on the desktop's wallpaper (`~/.config/os-shell/wallpaper`, a PNG or JPEG file or a link to one, or else the silk; `OS_SHELL_WALLPAPER` names another file, or `silk`) and on every monitor, laid out as on a Mac. Everything is on the middle line: the date and the time hang from the top, and make room for Lumen ID when it comes down from the camera's edge; at the foot are the player while something plays, the person, the capsule for the password, and a quiet line that says how to sign in. The lower right corner has the power button, which opens a menu (sleep, restart, shut down), the upper one the network and the battery, and Caps Lock while it is on. What lies straight on the wallpaper is white with a soft shadow, in the light and the dark alike: as on a phone, the wallpaper has a light shade all over, as deep as its own light asks for. It is the one that liquid-glass-engine lays over the desktop's wallpaper: `os-lock` asks for its depth when it starts (`wallpaper_shade` in the stats) and paints it into its own picture, so locking changes nothing behind the controls. The glass is that of every other panel (`RegularGlassMaterial::Compositor`; `os-lock` draws it itself), and light or dark by the same rule: light with black ink where the shaded wallpaper is brighter than 0.55 to the eye (`perceivedBrightness`), else dark with white ink, one tone for all of the screen. The time is of the same glass, but the light one whatever lies behind, which makes the digits brighter than the picture. A stroke is all rim, so its glass has a lens from edge to edge, a quarter of the blur, a bevel lit from the upper left and a wide, faint shadow (the constants in `clock_view.cpp`). The light on their edges comes and goes with the pointer, as on the glass of the desktop (`clock_shape.cpp` traces the digits into the circles and bars that UiUi's glass is made of); Lumen ID is a bare glyph. `os-lock` holds the lock (`ext-session-lock-v1`), `libos_lock_ui.a` has the view controller and the PAM worker, and `os-lock-preview` shows the same screen in a plain window.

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
- `--before-sleep`: the lock covers the desktop at once, and no face is looked for until the machine has slept. Who closes the lid would open the lock again.
- `--mock-password TEXT`, and with it `--stats`: for automated tests in a private compositor only. Everyone can read the password in the process list.
- Do not start it on the desktop to try something. Use the preview, or the test below.

Its glass is as dense as the desktop's: it reads `~/.local/state/glass-tint` when it starts (0 clear, 1 tinted, 0.5 without one), which the slider in os-settings writes. The digits of the clock follow it too, with a 0.25 floor below 0.5 so they stay legible even at 0%.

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

One controller per surface. Its wallpaper follows light and dark by itself, if it is the silk, and calls `onUnlocked` `leaveDuration` (0.3 s) after the right password, also when its surface gets no frames. `onLeaving` comes at the start of that time, and `onEngaged` when somebody begins to type or a face is recognized.

## Out of the desktop

The wallpaper stays where it is. The windows and the bar sink back towards the middle of the screen, and the lock screen settles in front of them: one movement into the depth. Hyprland takes keys and clicks from the session with the request for the lock, but it draws the desktop until every monitor has a lock surface with a picture, and only then confirms the lock. `os-lock` uses that time and nothing after it: once `locked` came, no frame has anything of the desktop.

1. The lock is requested at once, as ever, and a cover hung over the desktop, all but transparent: the whole lock screen once more on a layer surface, since a lock surface with a picture would end the desktop. It takes no input. Meanwhile the lock surfaces draw their first picture beside the screen (`held_output.hpp`). The cover's first frame starts the rest.
2. `concealDesktop` has the bar sink into the middle, `liquid-glass-engine` the windows (`reveal.hpp`), the one in front ahead of the others. They go to 74 and 77 % of their size, fade on the way and are gone after 0.2 s, still getting smaller. While they fade they go out of focus, and the bar with them, by some 9 points in the end (`GlesPipeline::defocus`). The wallpaper behind them never does: it is the lock screen's as well, and would only waver. Over that the controls of the cover settle from 1.22 times their size and distance from the middle, on the spring of the way out of the lock, only slower: the outermost first, soon at speed and then slower all the way, without a bounce. The cover's wallpaper, the same as the one behind it, hides what is left of the desktop after 0.21 s. What is of glass, the clock too, comes along with it: before that it would show black. `SystemControlService` and MPRIS start here, while the cover is hardly seen: that takes some frames.
3. After 0.22 s, right behind a frame of the cover, the lock surfaces get their picture and go on where the cover is by then, in the middle of the movement, which ends some 0.3 s later. Drawn beforehand, that takes 5 ms. Without it the cover would stand still for 25 to 200 ms. No key reaches the lock before this, so it cannot come much later (`tests/e2e/scene-ends.sh`: the password comes at once). The session has no input since step 1. Behind the lock the cover becomes the curtain of the way out: nothing but its wallpaper.

There is none of it with `--before-sleep`, and none where the session was locked before (boot, or after a lock screen that died): `os-lock` asks Hyprland first, and takes no answer for a locked one. A cover that is not drawn within 0.25 s is left out. The shell brings its bar back by itself 1.5 s later, behind the lock, in case another lock screen opens it.

## Into the desktop

A lock surface is there or gone, nothing in between. So `os-lock` hangs a curtain: the same wallpaper on a click-through overlay panel, below the lock for as long as that is there. It is what the cover leaves; where there was none it is made as soon as the lock is confirmed. A new one takes 0.1 s, longer than an animation may stand still, and with the first character or the first look at a face (`onEngaged`) one is always running.

1. The right password: the controls fade in 0.11 s. A third of the way in, once the first and dearest frame of that is drawn, `revealDesktop prepare` tells `os-shell` to map its bar with nothing on it yet.
2. The lock opens onto the curtain, which looks the same. `revealDesktop`: as on a Pixel, the bar grows out of the middle of the screen as one, its outermost things seen first and the middle of the dock last, and the curtain dissolves over the desktop and its windows in 0.18 s.
3. The wallpaper never moves, in or out: the desktop, the lock screen and the curtain all show the same picture in the same place.

Nothing of it can hold up the way out: without `os-shell`, the layer shell or a drawn curtain (0.15 s at most) the lock opens all the same. `../../tests/e2e/run-integrated.sh OUTDIR unlock` tests it with the real shell, over windows and without, with the bar docked and hidden.

## Lumen ID

`LumenIdPill` is the glyph below the camera, painted by `face_id_painter` on the wallpaper, without any glass, white and then emerald in the light and the dark alike (a soft shadow sets it off from the brightest folds): a function of one pose, which springs move from state to state. It comes down from the edge of the screen, where the clock has left room for it since the lock screen came (`biometricSoon`, if there is a daemon to ask), looks around and blinks; it locks on to a face; a match closes it into a ring that tumbles once and is checked; an unknown face makes it frown, shake its head and shrink into a button. The line below the password says what it means, and a click on either looks again.

A match does not leave the checkmark on the screen: it glides back up into the camera's edge (`retract`), and the clock takes its place again. Where the lock opens by itself, it does so with the last of that, 0.73 s after the match. Where a key is waited for, it goes after 0.85 s, and `아무 키나 눌러 시작` has the place of the password. The next look at a face brings it down again.

It has a timer only while it moves: hidden, matched, after a timeout or after an unknown face it costs nothing. `os-lock-preview --lumen-id MODE` shows each state, `face-detected` and `matched-hold` to look at.

## The password

What is typed goes from the surface's key handler into `Secret` and nowhere else. The capsule is told the number of characters and shows as many dots: no input method sees the password, and no copy of it is left in a string.

## PAM

- Service `hyprlock`, or `login` if there is no such file.
- Hyprlock's file has only an `auth` line. `pam_acct_mgmt` on it would apply `/etc/pam.d/other`, which denies everyone: the right password would never unlock. Account rules are then taken from `login` (`PamAuthBackend::accountService()`).
- `pam_faillock` locks the account after three failures by default. Its message is shown under the field. `os-lock-preview --pam` counts, too.
- A face is not a way around `pam_faillock`: before one opens the lock, the auth rules of the service `os-lock-face` are asked (`greeter/os-lock-face.pam`, installed as `/etc/pam.d/os-lock-face`), then the account rules. And after three wrong passwords at one lock, on whichever screens, only the password opens it (`BiometricClient::passwordFailed()`).
- The password is in one locked page that is left out of core dumps, and is wiped when it is cleared, moved over, destroyed, and as soon as `pam_authenticate` returns. A unit test searches the process's memory for leftovers.

## Tests

`tests/e2e.sh build/os-lock-preview OUTDIR [SCENE...]` runs `minute idle pictures unlock controls motion`, `looks looks-light` (a picture of every look there is) and `lumen-id lumen-rest lumen-motion` (every state of Lumen ID, what it costs, and its movement; with a file `KEEP_FILMS` in the scene's output directory the recorded frames stay), each in its own bubblewrap sandbox with a private headless Hyprland; see `tests/sandbox.sh`. The live session is never involved. The unit tests run libpam for real, but only with configurations in a scratch directory.

`tests/e2e/lock-session.sh [OS_LOCK] [OUTDIR] [SCENE...]` locks and unlocks for real, in the same kind of sandbox: `session` (mock password, hanul-ime, a second monitor), `pam` (as Super+L starts it, with a private `/etc/pam.d`) and `ends` (refused, killed, compositor gone) and `lumen` (a face opens it, another one does not).
