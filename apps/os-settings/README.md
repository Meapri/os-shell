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

## What it writes

- `~/.config/hypr/config/inputs.lua`: only the value the user changed, only if its key is on exactly one line with a plain literal. Everything else stays byte for byte.
- `~/.local/state/quickshell-bar-{prefs.json,edge}` and `os-shell-prefs.json`, through `os_services`.
- Layout, Aero Snap and border resizing are set live in Hyprland and end with the session. The app sets them again after a reload while it is open.
- `systemctl --user enable|disable|restart hanul-ime.service`. It never touches fcitx5.

## Lumen ID

The section Lumen ID lists the enrolled faces and opens the sheet (`LumenIdStudio`) for enrollment and the recognition test. Both run `/usr/local/bin/lumen-id … --json`, enrollment and every other change under `pkexec`, and follow its lines as they come (`LineProcess`, `LumenIdScan`). Cancelling, Escape, another section and closing the window all hang up the pipe: a process of root ignores this user's signals, but `lumen-id` ends as soon as nobody reads, and the camera goes off with it. The camera's picture is only ever in memory.

## How it is laid out

Each section is one thing with one name. They stand in four groups (`kList` in `Options.h`): what is on the screen, what it is connected to, what it is worked with, and the machine. Up, Down and Tab follow that order; the numbers of `--section` do not.

A page begins with its answer, and that is the largest thing on it. The section's own name is small, since the sidebar says it already.

| | |
|---|---|
| `Level` | an amount in large figures, with the whole width to set it: brightness, volume, pointer speed, battery |
| `Hero` | a state in words, with the control that changes it: the network, the device, 한글 or 영문, Lumen ID |
| `ChoiceTiles` | three choices that need a sentence each: the layout, the power profile |
| `SettingRow`, `SliderRow` | a setting; a hairline divides two of them |
| `Facts`, `Readings` | what can only be read, set as text so that it never looks like a setting |

What can be set lies on a soft surface; what can only be read lies on the window itself, so a page never becomes a stack of equal cards. Nothing with an edge lies in something else with one. Symbols are for things in a list (a network, a device, a face), not for settings.

## How it looks

Soft and round, on opaque surfaces without glass (`theme` in `Widgets`). Cobalt is for what is on or chosen, and tints the section that is open; Emerald and Amber always come with a word, Coral shows under the pointer of what deletes and in its second question.

The window opens at 880×600 and shrinks to 760×480, where all sections still fit: a sidebar of 192, and one column of 592 whose text shares one left edge. Surfaces reach 16 further on both sides.

- Gaps are 4, 8, 12, 16, 24, 32 or 48. Text is 20, 14, 13 or 12, and 32 for amounts. Numbers that change have digits of one width.
- Everything low is a pill: buttons and segments 30, sections 32, switches 38×22, a slider's track 6 with a knob of 18. Surfaces have corners of 18, what lights up 6 inside them 12, the sheet 20.
- A surface has a hairline and a shadow of 8 at 6 %.
- Switching sections is instant, as it is done with the arrow keys. A press scales to 0.97 in 140 ms, a switch or a choice takes 150 ms, the sheet 200 ms in and 140 ms out, all `ease-out` (`motion` in `Controls`).

`Controls` has the switch, slider, segments and progress bar, `Widgets` the buttons, rows, groups and pages.

## Tests

`tests/e2e.sh build/os-settings OUTDIR [SCENE...]` runs every scene in its own bubblewrap sandbox with a private headless Hyprland; see `tests/sandbox.sh`. The live session is never involved. The `lumen` scenes need `/usr/local/bin/lumen-id` to exist; `tests/fake_lumen_id.py` lies over it in the sandbox and draws a face, so no camera is used.
