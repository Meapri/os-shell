# xwayland
# Which windows get our titlebar, its theme and side, and the plugin going and coming back under open windows.
. /tmp/e2e/windows.sh; shell; S=~/.local/state
off() { echo off > $S/window-buttons; hyprctl reload > /dev/null; sleep ${1:-.6}; }; on() { rm -f $S/window-buttons; hyprctl reload > /dev/null; sleep ${1:-.6}; }
bright() { [ $(grim -g "$1,$2 1x1" -t ppm - | tail -c 3 | od -An -tu1 | awk '{print $1}') -gt 128 ] && echo light || echo dark; }
trampolines() { grep -c 'xp 00000000 00:00 0' /proc/$HPID/maps; }
kitty > $O/kitty.log 2>&1 & gnome-text-editor > $O/editor.log 2>&1 & kitty --title Picture-in-Picture --class pip > $O/pip.log 2>&1 &
env -u WAYLAND_DISPLAY DISPLAY=:0 alacritty --class x11 > $O/x11.log 2>&1 & env -u WAYLAND_DISPLAY DISPLAY=:0 GDK_BACKEND=x11 gnome-calculator > $O/x11gtk.log 2>&1 &
env -u QT_WAYLAND_DISABLED_INTERFACES -u QT_WAYLAND_DECORATION dolphin > $O/dolphin.log 2>&1 &
D=org.kde.dolphin; opened kitty $EDITOR_ pip x11 gnome-calculator $D
is "kitty, X11, Qt that leaves it to us" "$(titlebars kitty)$(titlebars x11)$(titlebars $D)" 111
is "not GTK, GTK on X11, picture in picture" "$(titlebars $EDITOR_)$(titlebars gnome-calculator)$(titlebars pip)" 000
front $D; hyprctl dispatch "hl.dsp.send_shortcut({mods=\"CTRL SHIFT\",key=\"N\",window=\"address:$(address $D)\"})" > /dev/null; sleep 1.2; shot dialog
is "nor a dialog" "$(for a in $(hyprctl -j clients | jq -r --arg c $D '.[]|select(.class==$c).address'); do hyprctl decorations address:$a | grep -c Titlebar; done | sort | xargs)" "0 1"
for c in pip gnome-calculator $D; do hyprctl dispatch "hl.dsp.window.kill({window=\"address:$(address $c)\"})" > /dev/null; done; sleep .6
b=$(state x11); front x11; btn x11 $MIN $MIDDLE; is "X11: minimize" "$(space x11)" special:bubble; icon 6 6; is "X11: back" "$(state x11)" "$b"

put kitty 20 48 600 200; front kitty; is "light" "$(bright 60 29)" light
echo dark > $S/system-theme; hyprctl reload > /dev/null; sleep .8; is "dark after a reload" "$(bright 60 29)" dark; shot dark
echo light > $S/system-theme; sed -i 's/"right"/"left"/' $S/quickshell-bar-prefs.json; hyprctl eval 'require("config.windowbuttons").sync()' > /dev/null; sleep .5; is "light without one" "$(bright 60 29)" light; shot left
click $((20 + MAX)) 29; is "left: maximize" "$(state kitty | cut -d' ' -f5)" 1; click $MAX 19; click $((20 + MIN)) 29; is "left: minimize" "$(space kitty)" special:bubble; icon 3 6
sed -i 's/"left"/"right"/' $S/quickshell-bar-prefs.json; hyprctl eval 'require("config.windowbuttons").sync()' > /dev/null

b=$(state kitty); off 1; is "unloaded: nothing of it in memory" "$(mapped)" 0; is "unloaded: no bars" "$(titlebars kitty)$(titlebars x11)" 00; n=$(trampolines); is "the window has its space back" "$(state kitty)" "20 10 600 238 0 1"; shot off
on 1; is "loaded: as before" "$(titlebars kitty)$(titlebars x11)$(titlebars $EDITOR_) $(state kitty)" "110 $b"
front $EDITOR_; btn $EDITOR_ 97 23; is "its own minimize works again" "$(space $EDITOR_)" special:bubble
for _ in $(seq 20); do off .12; on .12; done; sleep .8; is "20 more rounds" "$(alive) $(titlebars kitty) $(state kitty)" "yes 1 $b"
for _ in $(seq 10); do hyprctl reload > /dev/null; done; sleep .6; is "10 reloads: one bar" "$(titlebars kitty)" 1
off .8; is "no hook left" "$(mapped) $(trampolines)" "0 $n"; click 300 100; is "the compositor lives" "$(alive)" yes
