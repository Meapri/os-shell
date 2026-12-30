# Optional visual and interaction pass under tests/sandbox.sh. Pass
# --ro-bind "$HOME/.local/lib/lumen-glass.so" /tmp/lumen-glass.so to test the plugin.
if test -f /tmp/lumen-glass.so; then
    hyprctl plugin load /tmp/lumen-glass.so
    hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true })'
    yes_ "LumenGlass ready" 'hyprctl repl "return tostring(hl.plugin.lumen_glass.ready())" | grep -q true'
fi

park() {
    inject move 1279 799
}

quit_preview() {
    say probe quit .2
    wait "$pid_probe"
    from[probe]=0
    never probe "failed|rror|warning" "clean preview log"
}

lock --delay 800
park
says 'light=0 .*media=0' "dark, no media"
shot dark
theme light
says 'light=1' "light"
sleep .6
shot light
play
says 'media=1' "media starts"
sleep .5
shot media-light
theme dark
says 'light=0' "back to dark"
sleep .6
shot media-dark
open_power
press power/off
park
sleep .6
shot confirm
inject type '<Esc>'
says 'hint=\[\]' "Escape cancels confirmation"
kill "$PLAYER"
says 'media=0' "media stops"
sleep .4
inject type 'wrong<Enter>'
sleep .24
shot progress
says 'checking=0 .*failures=1' "password denied"
inject hold 58 40 type 'abcde'
says 'caps=1 .*dots=5' "Caps Lock and a new attempt"
sleep .7
shot error-dark
theme light
says 'light=1' "light error"
sleep .6
shot error-light
quit_preview
cp "$O/probe.log" "$O/entry.log"

theme dark
lock --lumen-id matched-wait
park
says 'unlocked=0 .*lumenId=matched' "a match waits for a key"
sleep .5
shot matched-dark
theme light
says 'light=1 .*lumenId=matched' "a match survives a theme change"
sleep .6
shot matched-light
still "waiting for a key"
press dismiss
yes_ "the inline prompt unlocks too" 'grep -q "^unlocked" "$O/probe.log"'
if kill -0 "$pid_probe" 2>/dev/null; then say probe quit; fi
wait "$pid_probe"
from[probe]=0
never probe "failed|rror|warning" "clean matched-wait log"
cp "$O/probe.log" "$O/matched.log"

theme dark
cp /tmp/cover.png ~/.face
lock
park
shot avatar
say probe controls .12
at=$(recent probe | awk -F'|' '$1 == "control" && $2 == "power/menu" {print $3, $4; exit}')
inject move $at
shot hover
sleep 1.5
still "stationary pointer"
quit_preview

if test -f /tmp/lumen-glass.so; then
    for field in gl_errors rejected plates fill_failures; do
        value=$(hyprctl repl "return hl.plugin.lumen_glass.stats().$field" | tail -1 | tr -d '"' | cut -d. -f1)
        if [[ $value = 0 ]]; then ok "$field=0"; else bad "$field" "$value"; fi
    done
fi
