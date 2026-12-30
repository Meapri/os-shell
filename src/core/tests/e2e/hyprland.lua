-- Private test session: one 1920x1200 output at 1.5x (1280x800 points), undecorated and still.
hl.monitor({ output = "", mode = "1920x1200@60", position = "0x0", scale = 1.5 })
hl.config({
    general = { layout = "scrolling", gaps_in = 0, gaps_out = 0, border_size = 0 },
    decoration = { rounding = 0, blur = { enabled = true }, shadow = { enabled = false } },
    animations = { enabled = false },
    misc = { disable_hyprland_logo = true, disable_splash_rendering = true, force_default_wallpaper = 0, focus_on_activate = true },
    cursor = { inactive_timeout = 0 },
    ecosystem = { no_update_news = true, no_donation_nag = true },
    xwayland = { enabled = false },
})
-- What hmp.lua does with minimize requests, in short
hl.on("window.minimize", function(w, minimized)
    if minimized == false or not w or not w.mapped then return end
    hl.dispatch(hl.dsp.window.move({ workspace = "special:bubble", window = "address:" .. w.address, follow = false }))
end)
require("config.lumenglass")
