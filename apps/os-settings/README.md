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
| `--section ID` | the same, at a section: 0–6 or `appearance network sound input windows agent power` |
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

## Tests

`tests/e2e.sh build/os-settings OUTDIR [SCENE...]` runs every scene in its own bubblewrap sandbox with a private headless Hyprland; see `tests/sandbox.sh`. The live session is never involved.
