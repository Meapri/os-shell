# os-settings

The Settings app: one native window (UiUi on IPR Vulkan, `libos_services.a`), started on demand. Nothing of it stays when it is closed.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release   # -DOS_SHELL_USE_PREBUILT_SDK=OFF builds the SDK too
ninja -C build && ctest --test-dir build
cmake --install build --prefix ~/.local
```

## Command line

| | |
|---|---|
| `os-settings` | opens it, or brings the open window to the front |
| `--section ID` | the same, at a section: 0–6 for `appearance network sound input windows agent power`, or by name also `bluetooth trackpad lumen about` |
| `--toggle` | closes it when it is open, opens it when it is not |
| `--light`, `--dark` | the first appearance; without them it follows the desktop |
| `--stats` | launch times, then `stats`, `state` and `controls` on stdin (for tests) |

Exit status 2 for arguments it does not know.

## Socket

`$XDG_RUNTIME_DIR/os-settings.sock`, one line in, one line out: `show [ID]` → `ok`, `quit` → `ok`, `ping` → `ok PID`, anything else → `error …`.

A window stops listening the moment it is told to close, so a launch right after that opens the next one. SIGTERM, SIGINT and SIGHUP close it the same way; a second one ends it at once.

## What it listens to

`hanul-ctl watch` runs while the section for the keyboard is open, `pactl subscribe` while the one for sound or Bluetooth is (`Model::listen`, `followBluetoothSound`). Both end two seconds or less after another section is opened, and with the window.

## What it writes

- `~/.config/hypr/config/inputs.lua`: only the value the user changed, only if its key is on exactly one line with a plain literal. Everything else stays byte for byte.
- `~/.local/state/quickshell-bar-{prefs.json,edge}` and `os-shell-prefs.json`, through `os_services`.
- `~/.local/state/glass-tint`: how dense the Liquid Glass is, `0.00` to `1.00`. Without the file, or when it holds something else, `0.50`. A running compositor is told through `hyprctl repl`, one call at a time (`GlassTintSender`); without the lumen-glass plugin nothing happens.
- Layout, Aero Snap and border resizing are set live in Hyprland and end with the session. The app sets them again after a reload while it is open.
- `systemctl --user enable|disable|restart hanul-ime.service`. It never touches fcitx5.
- `pactl set-card-profile` for the codec of a Bluetooth headset. WirePlumber remembers it. The list is what PipeWire offers for the connected device (`BluetoothSound`), followed through `pactl subscribe` while the section is open.

## Lumen ID

The section Lumen ID lists the enrolled faces and opens the sheet (`LumenIdStudio`) for enrollment and the recognition test. Both run `/usr/local/bin/lumen-id … --json`, enrollment and every other change under `pkexec`, and follow its lines as they come (`LineProcess`, `LumenIdScan`). Cancelling, Escape, another section and closing the window all hang up the pipe: a process of root ignores this user's signals, but `lumen-id` ends as soon as nobody reads, and the camera goes off with it. The camera's picture is only ever in memory.

## How it is laid out

Each section is one thing with one name. They stand in four groups (`kList` in `Options.h`): what is on the screen, what it is connected to, what it is worked with, and the machine. Up and Down follow that order; the numbers of `--section` do not. Tab goes through the controls of the page.

The window opens at 880×600 and shrinks to 760×480. A sidebar of 192 runs its full height. Beside it stand one line with the name of the section, its state in a few words (`Page::summary`) and the window's buttons, and under that a list of cards that scrolls. The name and the headings of the cards share one left edge; the window's buttons end where the cards end, or stand in the sidebar when they are kept at the left.

| | |
|---|---|
| `Cards` | the page: headings, rows and notes on the SDK's own inset list. A row says what it is at its left and keeps a box at its right for the page's controls |
| `SectionList` | the sidebar, on the SDK's sidebar list |
| `Form` | puts the SDK's controls into those boxes and keeps each one across refreshes, per box, so that a drag or an animation is never cut off |
| `Sheet` | what opens over the window: `LumenIdStudio`, `BrightnessSheet` and `QuestionSheet` |

`Cards` fills the cells that changed itself. The SDK's `reconfigureItemsAtIndexPaths` crashes on a list with separators whose layout waits for an update, which every change of theme causes.

A list whose rows come or go is set anew, which takes its controls out of the window for a moment. While one of them is held, `Page` lets the rows wait until it is let go (`Cards::postpone`); otherwise a service that reports in the middle of a click would swallow it.

A sheet is configured after it has been made, never in its constructor: the SDK asks for a `shared_ptr` to it.

## How it looks

Opaque, without glass, and grey: no color has a hue (`Theme` in `Style`). Standard is a light grey window with white cards and ink of 70 % black, Dark has three steps of near black and white ink. What is on or set is a 50 % grey under a white knob. Nothing has an outline; hairlines only divide the rows of a card and the sidebar from the page. The one ring is the keyboard's focus.

All text keeps a contrast of at least 4.5:1 to what it lies on, also when it cannot be pressed. Text is 21 and 17 Bold for the names of the section and the window, 12.5 Semibold for headings, 13 for rows and 11.5 for what explains them.

Switches, sliders and segments are the SDK's, in these greys. Its own greys lean towards blue, so the parts that would show it are painted again (`paintPart` in `Controls`). Switches and sliders are drawn at two thirds of the SDK's size (`os_shell/compact.hpp`), which fits a pointer rather than a thumb.

## Tests

`tests/e2e.sh build/os-settings OUTDIR [SCENE...]` runs every scene in its own bubblewrap sandbox with a private headless Hyprland; see `tests/sandbox.sh`. The live session is never involved. The `lumen` scenes need `/usr/local/bin/lumen-id` to exist; `tests/fake_lumen_id.py` lies over it in the sandbox and draws a face, so no camera is used.

`held`, `listeners` and `reopen` guard what is easily lost: a click while rows change, the end of what the app listens to, and a launch while the last window closes. `helpers.sh` keeps one mouse and one keyboard plugged in for the whole scene; with a new one for every `inject`, the compositor drops what the app has not bound in time.
