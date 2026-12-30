-- Private test session: one 1920x1200 output at 1.5x (1280x800 points).
hl.monitor({ output = "", mode = "1920x1200@60", position = "0x0", scale = 1.5 })
hl.config({
    general = { gaps_in = 0, gaps_out = 0, border_size = 0, layout = "scrolling", resize_on_border = true, snap = { enabled = true } },
    decoration = { rounding = 14, blur = { enabled = false }, shadow = { enabled = true, range = 30 } },
    animations = { enabled = false },
    misc = { disable_hyprland_logo = true, disable_splash_rendering = true, force_default_wallpaper = 0, enable_anr_dialog = false, background_color = "rgb(8f9296)" },
    ecosystem = { no_update_news = true, no_donation_nag = true },
    xwayland = { enabled = false },
})
hl.window_rule({ match = { class = "^os-settings$" }, float = true, center = true })
require("config.inputs") -- a copy of the user's own
hl.config({ input = { emulate_discrete_scroll = 0 } })
