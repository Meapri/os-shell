# Settings over a page of the opposite tone. The window is opaque by design and has no glass: its theme decides.
if [ "$THEME" = dark ]; then PAGE=ffffff INK=light NAME=settings-adaptive-dark-over-white; else PAGE=000000 INK=dark NAME=settings-adaptive-light-over-black; fi
echo "Settings, $THEME, over a #$PAGE page"
glassed() { hyprctl repl "return hl.plugin.lumen_glass.stats().$1" | tail -1 | tr -d '"' | cut -d. -f1; }
agentd; shell
DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent kitty --config NONE --class page --title page -o background=#$PAGE -o cursor_blink_interval=0 -o update_check_interval=0 -o confirm_os_window_close=0 sh -c 'printf "\033[?25l"; exec sleep 600' > /dev/null 2>&1 &
until_ '[ -n "$(address page)" ]'; put page 0 0 1280 800; sleep .5; before=$(glassed active_surfaces)
do_ toggleSettings; yes_ "it opens" '[ -n "$(address os-settings)" ]'; sleep 2.5; shot $NAME
is "it asks the compositor for no glass" "$(glassed active_surfaces)" "$before"
read -r x y w h <<< "$(box os-settings)"; echo "        window $x,$y ${w}x$h"
corner=$(python3 -I /tmp/e2e/contrast.py $O/$NAME.png $INK $(( (x + 247) * 3 / 2 )) $(( (y + 22) * 3 / 2 )) 160 54); expect "its title: $corner:1" "$(echo "$corner >= 4.5" | bc)"
pid=$(pgrep -x os-settings); sw() { awk '/ctxt_switches/ {n += $2} END {print n + 0}' /proc/$pid/task/*/status; }
settle; a="$(sw) $(awk '{print $14+$15}' /proc/$pid/stat) $(glassed frames)"; sleep 5; is "at rest for 5 s: wakeups, ticks and frames of glass" "$(sw) $(awk '{print $14+$15}' /proc/$pid/stat) $(glassed frames)" "$a"
is "no error" "$(glassed gl_errors)" 0; do_ toggleSettings; yes_ "it closes" '[ -z "$(address os-settings)" ]'
clean
