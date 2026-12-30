# Font settings

A copy of the font settings in use, laid out as in `~/.config`. They are tuned for the laptop's own display: a Samsung SDC425A OLED, 1920×1200 at a scale of 1.5. Its subpixels are not in RGB stripes, so text is smoothed in gray instead of in color, with slight hinting. Nothing installs these files by itself.

| File | What it sets |
|---|---|
| `fontconfig/fonts.conf` | gray antialiasing, slight hinting, real weights instead of Medium for everything, fallbacks for Korean and emoji |
| `fontconfig/xft.Xresources`, `environment.d/90-xft.conf` | the same for X11 programs |
| `gtk-3.0/settings.ini`, `gtk-4.0/settings.ini` | the whole files; only `gtk-xft-rgba=none` belongs to the tuning |
| `kitty/kitty.conf` | the whole file; the two `symbol_map` lines belong to the tuning |

Two settings are not files:

```sh
gsettings set org.gnome.desktop.interface font-antialiasing grayscale
gsettings set org.gnome.desktop.interface font-hinting slight
```

Programs read them when they start. X11 programs need a new login.
