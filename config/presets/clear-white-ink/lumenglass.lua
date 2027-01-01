-- LumenGlass: analytic Liquid Glass behind the shell's registered cards, drawn by our own plugin
-- (source in ~/Projects/liquid-glass-engine/compositor, `make test install`).
--
--   off:   echo off > ~/.local/state/lumen-glass && hyprctl reload
--   on:    rm ~/.local/state/lumen-glass && hyprctl reload
--   sync:  hyprctl eval 'require("config.lumenglass").sync()'   (new theme, no reload)
--
-- It replaces liquidglass.lua: both plugins need the same render hook, so the second one to load
-- refuses to start.
-- Without the plugin (off, file missing, Hyprland updated) the shell goes back to its frosted look:
-- this file turns Hyprland's blur on for its layers.
-- No popen, os.execute or hyprctl in this file: they would hang Hyprland's startup.

local HOME      = os.getenv("HOME") or ""
-- "/./": the plugin of 2027-01-01 00:33 cannot leave a running Hyprland, and the same path would bring its
-- old code back. After the next login the plain path works again.
local PLUGIN    = HOME .. "/.local/lib/./lumen-glass.so"
local STATE     = HOME .. "/.local/state/"
local BUILT_FOR = "0.57.2" -- after a Hyprland update: `make clean install`, then change this
                           -- (the plugin also checks the ABI and the exact binary itself)

local M = { active = false }

local function read(path)
    local file = io.open(path, "rb")
    if not file then return nil end
    local text = file:read(65536)
    file:close()
    return text
end

local function firstLine(path)
    return (read(path) or ""):match("^[^\r\n]*")
end

-- How dense the glass is: 0 clear, 0.5 as Apple has it, 1 tinted. The slider in os-settings writes the file and tells the
-- running plugin itself, so this only matters at the start and after a reload.
local function glassTint()
    local value = tonumber((firstLine(STATE .. "glass-tint") or ""):match("^%s*(%-?%d*%.?%d+)%s*$"))
    return value and math.min(math.max(value, 0), 1) or 0.5
end

-- Colorless crystal: any color in the glass comes from what is behind it. White rim and caustic keep
-- the light white, zero sigma absorbs nothing.
local function crystal(mode)
    local function tone(container, guard)
        return {
            surfaceContainer = container, rim = "#ffffff", caustic = "#ffffff",
            sigma = { 0.0, 0.0, 0.0 }, guard = guard,
        }
    end
    return {
        revision = "crystal", mode = mode,
        light = tone("#ffffff", 0.39),
        dark = tone("#141416", 0.086),
    }
end

-- Hands the crystal palette for the current mode to the plugin. lumen-palette.json is not read.
function M.sync()
    local lg = hl.plugin.lumen_glass
    if not lg then return false end
    local mode = firstLine(STATE .. "system-theme")
    if mode ~= "dark" then mode = "light" end
    local ok, err = lg.set_palette(crystal(mode))
    if not ok then print("lumenglass: " .. tostring(err)) end
    return ok == true
end

local wanted = firstLine(STATE .. "lumen-glass") ~= "off"
    and hl.version() == BUILT_FOR
    and not hl.plugin.hyprglass
    and firstLine(PLUGIN) ~= ""

-- Queued: Hyprland loads the plugin after this parse, then runs the config again with
-- hl.plugin.lumen_glass. A plugin the config stops asking for is unloaded the same way, and the
-- plugin tells its clients first.
if wanted then
    pcall(hl.plugin.load, PLUGIN)
    local lg = hl.plugin.lumen_glass
    if lg then
        -- system-theme nudges the plugin with the path of its tinted snapshot: only the mode matters here
        local set = lg.set_palette
        lg.set_palette = function(palette)
            if type(palette) == "string" then return M.sync() end
            return set(palette)
        end
        M.sync()
        local ok, err = lg.configure({
            enabled = true,
            budget_mib = 96, -- every pixel behind the glass is captured
            -- Light glass and black ink over something bright, dark glass and white ink over the rest. What belongs together keeps one tone.
            adaptive = true,
            tone_follows = { ["os-tray-menu"] = "os-bar", ["os-bubbles-tooltip"] = "os-bubbles" },
            clear_layers = {
                "os-bar", "os-osd", "os-bubbles", "os-bubbles-tooltip",
                "os-start-menu", "os-control-center", "os-notifications",
                "os-quick-agent", "os-launcher", "os-agent-hub", "os-session",
                "os-tray-menu", "os-spatial-ring", "os-overview", "os-snap-preview",
            },
            glass_tint = glassTint(),
        })
        M.active = ok == true
        if not ok then print("lumenglass: " .. tostring(err)) end
        if M.active and lg.set_window_rules then
            local rok, rerr = lg.set_window_rules({
                {
                    match = "^firefox$",
                    exclude_fullscreen = true,
                    regions = {
                        { edge = "top", size = 84, inset = 0, radius = 0, profile = "balanced_optical", mode = "alpha" },
                    },
                },
            })
            if not rok then print("lumenglass: " .. tostring(rerr)) end
        end
    end
end

-- windowrules.lua keeps Hyprland's own blur off for the layers LumenGlass owns
if not M.active then
    hl.layer_rule({
        name = "os-shell-fallback",
        match = { namespace = "^os-(bar|bubbles|bubbles-tooltip|osd|start-menu|control-center|notifications|quick-agent|launcher|agent-hub|session|tray-menu|spatial-ring|overview|snap-preview)$" },
        blur = true,
        blur_popups = true,
        ignore_alpha = 0.2,
    })
end

local runtime = os.getenv("XDG_RUNTIME_DIR")
if runtime then
    local flag, state = runtime .. "/liquid-glass", M.active and "on" or "off"
    if firstLine(flag) ~= state then
        local file = io.open(flag, "w")
        if file then
            file:write(state, "\n")
            file:close()
        end
    end
end

return M
