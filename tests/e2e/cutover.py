#!/usr/bin/env python3
"""cutover.py DIR   turns a Hyprland configuration (a copy of ~/.config/hypr) from Quickshell to os-shell.

The integrated test runs with the result, so docs/cutover-plan.md describes exactly what was tested. Every edit
names how often its text has to occur: a configuration that has changed since stops this before anything is
written. The rules of the old shell stay, so going back is a matter of the commands alone.
"""
import pathlib
import sys

CTL = "/home/naen/.local/bin/os-shell-ctl "  # Hyprland's PATH has no ~/.local/bin
GLASS = "bar|bubbles|osd|start-menu|control-center|notifications|quick-agent|launcher|agent-hub|session|tray-menu|spatial-ring|overview"

# hmp.lua before binds.lua, which uses it: Hyprland reloads as soon as a file is saved
edits = {
    "inputs.lua": [(4, "qs ipc call shell ", CTL)],
    "hmp.lua": [
        (1, 'local SHELL  = "qs ipc call shell "', f'local SHELL  = "{CTL}"'),
        # What the native bar reserves: 8 points to the edge, and 48 (docked to a side: 56) for itself
        (1, "local BAR_H, BAR_V = 50, 60 ", "local BAR_H, BAR_V = 56, 64 "),
        # Hyprland announces no move or resize, and os-shell never asks on its own
        (1, "local function set_preview(zone)\n",
         "-- Hyprland announces neither moves nor resizes, and os-shell does not poll for them\n"
         "local sync_timer\n"
         "function M.sync_shell()\n"
         "    if sync_timer then return end\n"
         "    sync_timer = hl.timer(function()\n"
         "        sync_timer = nil\n"
         '        hl.exec_cmd(SHELL .. "syncWindows")\n'
         '    end, { timeout = 50, type = "oneshot" })\n'
         "end\n\n"
         "local function set_preview(zone)\n"),
        (1, "local function place(win, b)\n", "local function place(win, b)\n    M.sync_shell()\n"),
        (1, '    set_preview("none")\n    return d\n', '    set_preview("none")\n    if d then M.sync_shell() end\n    return d\n'),
        # A press on the resize border starts no drag of ours
        (1, "        glue(hl.get_active_window())\n", "        glue(hl.get_active_window())\n        M.sync_shell()\n"),
    ],
    "binds.lua": [
        (1, 'local shellCall = "qs ipc call shell "', f'local shellCall = "{CTL}"'),
        # The window has its new size once the button is up; Hyprland does not tell
        (1, 'hl.bind(mainMod .. " + ALT + mouse:273", hl.dsp.window.resize())\n',
         'hl.bind(mainMod .. " + ALT + mouse:273", hl.dsp.window.resize())\n'
         'hl.bind(mainMod .. " + ALT + mouse:273", hmp.sync_shell, { non_consuming = true, transparent = true, release = true })\n'),
    ],
    "windowrules.lua": [
        (1, "-- These animate themselves in QML;",
         "-- os-shell: LumenGlass draws its glass, and every panel animates itself\n"
         "hl.layer_rule({\n"
         '  name = "os-shell-lumen-glass",\n'
         f'  match = {{ namespace = "^os-({GLASS})$" }},\n'
         "  blur = false,\n  blur_popups = false,\n  xray = false,\n})\n"
         'hl.layer_rule({ name = "os-shell-anim", match = { namespace = "^os-" }, no_anim = true })\n\n'
         "-- These animate themselves in QML;"),
        (1, "for _, m in ipairs(floatApps) do helper(m) end\n",
         "for _, m in ipairs(floatApps) do helper(m) end\n"
         'helper({ class = "^os-settings$" })\n'),
    ],
    "lumenglass.lua": [
        (1, "        blur = true,\n        blur_popups = true,\n        ignore_alpha = 0.2,\n    })\nelse\n",
         "        blur = true,\n        blur_popups = true,\n        ignore_alpha = 0.2,\n    })\n"
         "    hl.layer_rule({\n"
         '        name = "os-shell-fallback",\n'
         f'        match = {{ namespace = "^os-({GLASS})$" }},\n'
         "        blur = true,\n        blur_popups = true,\n        ignore_alpha = 0.2,\n    })\nelse\n"),
    ],
    "autostart.lua": [
        (1, """    hl.exec_cmd("env -u QT_IM_MODULE QT_IM_MODULES='wayland' quickshell")\n""",
         "    -- the shell is os-shell.service\n"),
    ],
}


def main() -> int:
    config = pathlib.Path(sys.argv[1]) / "config"
    result = {}
    for name, changes in edits.items():
        text = (config / name).read_text()
        for count, old, new in changes:
            if text.count(old) != count:
                print(f"{name}: expected {count} of {old.strip()!r}, found {text.count(old)}. Nothing was changed.")
                return 1
            text = text.replace(old, new)
        result[name] = text
    for name, text in result.items():
        (config / name).write_text(text)
    return 0


sys.exit(main())
