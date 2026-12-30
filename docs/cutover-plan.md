# Wave 4C: from Quickshell to os-shell

Nothing here has been done to the live session. Steps 1–3 are written and tested: `tests/e2e/cutover.py` applies them to
a copy of `~/.config/hypr`, and the whole integrated test (`tests/e2e/run-integrated.sh`) runs Hyprland with the result.

## What changes in `~/.config/hypr/config`

`cutover.py ~/.config/hypr` makes all of these edits, or none if any text it looks for has changed since.

| File | Change | Why |
|---|---|---|
| `binds.lua` | `shellCall = "qs ipc call shell "` → `"/home/naen/.local/bin/os-shell-ctl "` | Absolute, because **Hyprland's PATH has no `~/.local/bin`**: a bare `os-shell-ctl` would make every shortcut fail silently |
| `binds.lua` | one more bind: releasing Super+Alt+right button calls `hmp.sync_shell` | see below |
| `hmp.lua` | `SHELL`: the same replacement | Super tap, Super+/, snap preview |
| `hmp.lua` | `BAR_H, BAR_V = 50, 60` → `56, 64` | What the native bar reserves. With the old values snapped windows reach 6 points under it |
| `hmp.lua` | new `M.sync_shell()`, called by `place()`, at the end of a drag and after a press on a resize border | Hyprland announces no move or resize. The shell used to look once a second; os-shell never polls, so it has to be told (`syncWindows`) |
| `inputs.lua` | 4 gestures: the same command replacement | Not in the original list; without it the 4-finger gestures stop working |
| `windowrules.lua` | layer rule `^os-(bar\|bubbles\|osd\|start-menu\|control-center\|notifications\|quick-agent\|launcher\|agent-hub\|session\|tray-menu\|spatial-ring\|overview)$`: no blur, no xray | LumenGlass draws this glass |
| `windowrules.lua` | layer rule `^os-`: `no_anim` | The panels animate themselves |
| `windowrules.lua` | `helper({ class = "^os-settings$" })` | Floats, centered, at its own 920×620 instead of 76 % × 80 % |
| `lumenglass.lua` | the same `^os-(…)$` list in the fallback branch: blur, `ignore_alpha = 0.2` | Frosted look while the plugin is off |
| `autostart.lua` | the `quickshell` line goes | `os-shell.service` starts the shell |

The `^qs-` rules stay. They match nothing without Quickshell, and going back needs them.

## `~/.config/systemd/user/os-shell.service`

```ini
[Unit]
Description=Desktop shell
PartOf=graphical-session.target
After=graphical-session.target
ConditionEnvironment=WAYLAND_DISPLAY
StartLimitIntervalSec=30
StartLimitBurst=5

[Service]
ExecStart=%h/.local/bin/os-shell
Restart=on-failure
RestartSec=1
Slice=session.slice
# The settings window is a child of the shell and outlives a restart
KillMode=process

[Install]
WantedBy=graphical-session.target
```

`os-shell-ctl quit` and `systemctl --user stop os-shell` end it with status 0, so it is not restarted.

## Checklist

1. [ ] Back up: `cp -a ~/.config/hypr ~/.config/hypr.before-os-shell`
2. [ ] Write the unit file, `systemctl --user daemon-reload`
3. [ ] Stop the old shell: `systemctl --user stop quickshell-os.service`. It is a transient unit and does not come back.
       Then `pgrep -a quickshell` must be empty.
4. [ ] `python3 ~/Projects/os-shell/tests/e2e/cutover.py ~/.config/hypr`, then `hyprctl reload`; `hyprctl configerrors` must be empty
5. [ ] `systemctl --user enable --now os-shell.service`
6. [ ] `os-shell-ctl status`: `notificationServer` and `trayWatcher` are `true`, `surfaces.bar.glass` is `active`
7. [ ] By hand: Super, Super+A, Super+K, Super+Shift+K, Super+Tab, volume and brightness keys, 4-finger gestures, drag to an
       edge, `notify-send test`. Tray applications that register only once, at their start, need a restart.
8. [ ] Log out and in once: only os-shell starts

`hanul-ime.service` and `os-agentd.service` need no change and no restart.

**Back:** `systemctl --user disable --now os-shell`, put the backup in place of `~/.config/hypr`, `hyprctl reload`, and
`systemd-run --user --unit=quickshell-os -p KillMode=process -E "QT_IM_MODULES=wayland;fcitx" /usr/bin/quickshell`.

## Decisions for the user

- **Live pictures of Agent Spaces.** Hyprland tells windows on hidden workspaces to stop drawing, so the hub shows their last
  picture. `hl.window_rule({ match = { workspace = "r[90-99]" }, render_unfocused = true })` keeps some of them drawing:
  Alacritty does, kitty and GTK stop anyway. The price is that such windows draw all the time, hub or not. The integrated
  test uses the rule; `cutover.py` does not add it.
- **Windows moved by other programs** (`hyprctl`, `os-ctl`, Super+Alt+arrows): the window controls follow with the next event
  of Hyprland. Whoever wants them at once sends `os-shell-ctl syncWindows`.
