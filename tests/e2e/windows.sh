# Sourced by the scenes about window buttons (plugins/window-buttons).
click() { inject move $(( $1 - 1 )) $2 move $1 $2 sleep 60 click; sleep .8; }
btn() { local x y w h; read -r x y w h <<< "$(box $1)"; click $((x + w - $2)) $((y + $3)); } # CLASS FROM-RIGHT FROM-TOP
dbl() { inject move $1 $2 move $(($1 + 1)) $2 click sleep 80 click; sleep .8; }
state() { hyprctl -j clients | jq -r --arg c "$1" 'map(select(.class==$c))[0]|(.at+.size+[.fullscreen,.workspace.name])|map(tostring)|join(" ")'; }
space() { state $1 | cut -d' ' -f6; }
front() { hyprctl dispatch "hl.dsp.focus({window=\"address:$(address $1)\"})" > /dev/null; hyprctl dispatch "hl.dsp.window.alter_zorder({mode=\"top\",window=\"address:$(address $1)\"})" > /dev/null; sleep .3; }
icon() { inject move $(( 640 + (2 * $1 - $2 - 1) * 18 )) 772 click; sleep ${3:-.8}; } # N-TH OF TOTAL icons in the bottom bar
titlebars() { hyprctl decorations address:$(address $1) | grep -c Titlebar; }
mapped() { grep -c window-buttons.so /proc/$HPID/maps; }
opened() { local c; for c; do TRIES=150 until_ "[ -n \"\$(address $c)\" ]"; done; sleep 1.2; }
alive() { kill -0 $HPID 2> /dev/null && echo yes; }
MIN=98 MAX=61 CLOSE=24 MIDDLE=-19 # our own titlebar, from the right edge and the top of the window
export MOZ_ENABLE_WAYLAND=1 QT_QPA_PLATFORM='wayland;xcb'
EDITOR_=org.gnome.TextEditor
mkdir -p ~/.config/gtk-4.0; printf '[Settings]\ngtk-decoration-layout=:minimize,maximize,close\n' > ~/.config/gtk-4.0/settings.ini
[ -e ~/.local/lib/window-buttons.so ] || { echo "window-buttons.so is not installed"; bad "plugin" "missing"; }
