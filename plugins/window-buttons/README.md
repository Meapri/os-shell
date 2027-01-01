# window-buttons

A Hyprland plugin that gives every ordinary window working `– □ ×`:

- **Apps with a titlebar of their own** (GTK, Firefox, Electron, Qt with client-side decorations, os-settings) keep it.
  They are told that this desktop can minimize, so they show a live `–`, and pressing it minimizes.
- **Windows without one** (kitty, Alacritty, most X11 programs, Qt that leaves it to the server) get a titlebar in the
  look of the GTK header bars: title, buttons, drag, double click to maximize, resize at its edge.

Which is which comes from what the window asked for over xdg-decoration, KDE's server decoration protocol or the Motif
hints. No app is named anywhere. Dialogs, picture in picture, games, fullscreen windows and layers get nothing.

Minimizing is only announced (`window.minimize`); `~/.config/hypr/config/hmp.lua` parks the window in `special:bubble`,
and the shell's bar brings it back.

| File | |
| --- | --- |
| `titlebar.cpp` | layout and drawing, without Hyprland |
| `plugin.cpp` | the part inside Hyprland |
| `windowbuttons.lua` | loader and settings, for `~/.config/hypr/config/` |

## Build, test, install

    make            # build/window-buttons.so
    make test       # unit tests
    make install    # ~/.local/lib/window-buttons.so

The whole thing in a private headless Hyprland, with the files that are not installed yet:

    WINDOW_BUTTONS=$PWD/build/window-buttons.so ../../tests/e2e/run-integrated.sh /tmp/out windows titlebars

What goes wrong at the edges (presses that end elsewhere, titlebars on top of each other, narrow windows, a second screen,
windows that are hidden and come back) has scenes of its own here, and both kinds also run with the address sanitizer:

    make test-asan
    tests/run-edges.sh /tmp/out
    make B=/tmp/asan FLAGS="-O1 -g -fPIC -Wall -Wextra -fsanitize=address"
    ASAN=1 WINDOW_BUTTONS=/tmp/asan/window-buttons.so tests/run-edges.sh /tmp/out input places life windows titlebars

(`HYPR_CONFIG=dir` for another `~/.config/hypr`.)

## After a Hyprland update

The loader compares `hl.version()` and the plugin compares the exact commit, so after an update the plugin stays out
and windows look as Hyprland makes them. Then `make clean all test`, run the two scenes, `make install`, and change
`BUILT_FOR` in `windowbuttons.lua`.

## Off and on

    echo off > ~/.local/state/window-buttons && hyprctl reload
    rm ~/.local/state/window-buttons && hyprctl reload

Never overwrite the `.so` while it is loaded (`make install` replaces the file instead). A plugin loaded by hand with
`hyprctl plugin load` is not the configuration's: only `hyprctl plugin unload` removes it.
