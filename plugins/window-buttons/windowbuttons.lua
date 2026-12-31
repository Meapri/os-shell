-- Window buttons: minimize works in every app, and windows without a titlebar of their own get one, drawn by our own
-- plugin (source in ~/Projects/os-shell/plugins/window-buttons, `make test install`).
--
--   off:   echo off > ~/.local/state/window-buttons && hyprctl reload
--   on:    rm ~/.local/state/window-buttons && hyprctl reload
--   sync:  hyprctl eval 'require("config.windowbuttons").sync()'   (new theme or side, no reload)
--
-- Without the plugin (off, file missing, Hyprland updated) windows are as Hyprland makes them.
-- No popen, os.execute or hyprctl in this file: they would hang Hyprland's startup.

local HOME      = os.getenv("HOME") or ""
local PLUGIN    = HOME .. "/.local/lib/window-buttons.so"
local STATE     = HOME .. "/.local/state/"
local BUILT_FOR = "0.57.2" -- after a Hyprland update: `make clean test install`, then change this
                           -- (the plugin also checks the exact commit itself)

-- The headerbar colors of GTK 4, see ~/.config/system-themes/*/gtk4.css
local LOOKS = {
    light = { background = "#fafafa", foreground = "#09090b" },
    dark  = { background = "#09090b", foreground = "#fafafa" },
}

local M = {}

local function read(path)
    local file = io.open(path, "rb")
    if not file then return "" end
    local text = file:read(65536) or ""
    file:close()
    return text
end

function M.sync()
    local buttons = hl.plugin.window_buttons
    if not buttons then return false end
    local look = LOOKS[read(STATE .. "system-theme"):match("%a+")] or LOOKS.light
    local side = read(STATE .. "quickshell-bar-prefs.json"):match('"windowControlsCorner"%s*:%s*"(%a+)"')
    return buttons.configure({
        background = look.background, foreground = look.foreground,
        font = "Pretendard", side = side == "left" and "left" or "right",
    })
end

-- Height of the titlebar above a window. It is not part of w.at and w.size.
function M.inset(w)
    local buttons = hl.plugin.window_buttons
    return buttons and w and buttons.inset(w.address) or 0
end

-- Queued: Hyprland loads the plugin after this parse, then runs the config again with hl.plugin.window_buttons.
-- A plugin the config stops asking for is unloaded the same way.
if read(STATE .. "window-buttons"):match("%a+") ~= "off" and hl.version() == BUILT_FOR and read(PLUGIN) ~= "" then
    pcall(hl.plugin.load, PLUGIN)
    M.sync()
end

return M
