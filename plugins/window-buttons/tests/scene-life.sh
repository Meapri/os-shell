# xwayland
# Windows that go and come back, and the plugin that goes in between.
. /tmp/e2e/edges.sh; S=~/.local/state
off() { echo off > $S/window-buttons; hyprctl reload > /dev/null; sleep ${1:-1}; }; on() { rm -f $S/window-buttons; hyprctl reload > /dev/null; sleep ${1:-1}; }
env -u WAYLAND_DISPLAY DISPLAY=:0 /tmp/e2e/remap > $O/remap.log 2>&1 & R=$!; opened remap
turn() { kill -USR1 $R; sleep ${1:-.8}; }
is "one bar" "$(titlebars remap)" 1; put remap 200 200 500 300
turn; is "hidden" "$(hyprctl -j clients | jq '[.[]|select(.class=="remap" and .mapped)]|length')" 0; turn
for _ in 1 2; do turn; turn; done; is "shown again: still one bar" "$(titlebars remap)" 1; shot remapped
front remap; btn remap $MAX $MIDDLE; is "maximize" "$(state remap | cut -d' ' -f5)" 1; turn; turn; is "hidden while maximized: one bar" "$(titlebars remap)" 1
[ "$(state remap | cut -d' ' -f5)" = 1 ] && btn remap $MAX $MIDDLE
b=$(titlebars remap); turn; off; is "unloaded while it is hidden" "$(mapped)" 0; turn; is "shown without the plugin" "$(alive) $(titlebars remap)" "yes 0"
on; is "and with it again" "$(titlebars remap)" 1; btn remap $MIN $MIDDLE; is "minimize" "$(space remap)" special:bubble

term last; front last; btn last $MAX $MIDDLE; btn last $CLOSE $MIDDLE; yes_ "close while maximized" '[ -z "$(address last)" ]'
kill $R; sleep .5; is "the compositor lives" "$(alive)" yes

# A small window is not made larger by the plugin going and coming back
off; term small; put small 300 300 300 60; b=$(state small); on; off; is "small: keeps its size" "$(state small)" "$b"
