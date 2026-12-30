# Sourced by the sandbox before a scene.
O=/tmp/out; pass=0; fail=0
export FAKES=/tmp/fakes
mkdir -p $FAKES/{bin,state,sys/backlight/x}
echo light > $FAKES/state/system-theme; echo 50 | tee $FAKES/sys/backlight/x/{brightness,actual_brightness} > /dev/null
echo 100 > $FAKES/sys/backlight/x/max_brightness; echo "Volume: 0.40" > $FAKES/vol
tool() { printf '#!/bin/sh\n%s\n' "$2" > "$FAKES/bin/$1"; chmod +x "$FAKES/bin/$1"; }
tool wpctl "case \$1 in get-volume) cat $FAKES/vol;; set-volume) echo \"Volume: \$3\" > $FAKES/vol;; esac"
tool pactl "exec sleep 1000"
tool brightnessctl :; tool nmcli :; tool system-theme :
export PATH=$FAKES/bin:$PATH

ok() { echo "  ok    $1"; pass=$((pass + 1)); }
bad() { echo "  FAIL  $1   $2"; fail=$((fail + 1)); }
expect() { if (( $2 )); then ok "$1"; else bad "$1" "($2)"; fi; }
is() { if [[ "$2" == "$3" ]]; then ok "$1"; else bad "$1" "got <$2>, wanted <$3>"; fi; } # LABEL GOT WANTED
shell() { # starts the panels
    mkfifo /tmp/shell.in; /tmp/bin/tests/core_harness < /tmp/shell.in > $O/shell.log 2>&1 & SHELL_PID=$!
    exec {SHELL_IN}>/tmp/shell.in
    for _ in $(seq 100); do ctl ping > /dev/null 2>&1 && stats | grep -q "^wallpaper .*presents=[1-9]" && break; sleep .1; done; sleep .5
    # Without a pointer the seat has no focus, and hovering ends when an injector does
    /tmp/uiui/uiui-inject move 640 780 sleep 1000000 &
}
say() { echo "$1" >&$SHELL_IN; sleep "${2:-.2}"; }
ctl() { /tmp/bin/os-shell-ctl "$@"; }
stats() { # waits for the last line of the answer
    local n=$(wc -l < $O/shell.log); echo stats >&$SHELL_IN
    for _ in $(seq 100); do tail -n +$((n + 1)) $O/shell.log | grep -q "^state .*gpu=" && break; sleep .02; done
    tail -n +$((n + 1)) $O/shell.log
}
field() { stats | sed -n "s/^$1 .*\b$2=\([^ ]*\).*/\1/p" | tail -1; } # SURFACE FIELD
inject() { /tmp/uiui/uiui-inject "$@"; sleep "${AFTER:-.3}"; }
window() { /tmp/test_window "$@" > /dev/null 2>&1 & sleep .5; } # APP-ID TITLE RRGGBB
shot() { grim $O/$1.png; }
crop() { grim -s "${3:-3}" -g "$2" $O/$1.png; } # NAME "X,Y WxH" SCALE
active() { hyprctl -j activewindow | tr -d ' \n' | sed -n "s/.*\"at\":\[\([^]]*\)\],\"size\":\[\([^]]*\)\].*/\1,\2/p"; }
count() { hyprctl -j clients | grep -c '"pid":'; }
glassed() { hyprctl repl "return hl.plugin.lumen_glass.stats().$1" | tail -1 | tr -d '"'; }
theme() { echo "$1" > ~/.local/state/system-theme; hyprctl eval 'require("config.lumenglass").sync()' > /dev/null; say "$1" "${2:-.8}"; }
switches() { awk '/ctxt_switches/ {n += $2} END {print n}' /proc/$SHELL_PID/task/*/status; }
ticks() { awk '{print $14 + $15}' /proc/$SHELL_PID/stat; }
rest() { # LABEL SECONDS   no thread of the shell may run, and nothing may be drawn
    sleep .5; local before=$(stats | grep -o '^[a-z]* \|presents=[0-9]*\|updates=[0-9]*'); sleep .3
    local s=$(switches) t=$(ticks); sleep "${2:-3}"; local ds=$(( $(switches) - s )) dt=$(( $(ticks) - t ))
    local after=$(stats | grep -o '^[a-z]* \|presents=[0-9]*\|updates=[0-9]*')
    if (( ds == 0 && dt == 0 )) && [ "$before" == "$after" ]; then ok "$1: 0 frames, 0 wakeups, 0 CPU ticks in ${2:-3} s"
    else bad "$1" "$ds wakeups, $dt ticks in ${2:-3} s"; fi
}
finish() {
    kill -0 "$SHELL_PID" 2>/dev/null && ok "the shell is still alive" || bad "the shell died" "$(tail -3 $O/shell.log)"
    say quit .5; grep -q "^exit 0" $O/shell.log && ok "clean exit" || bad "clean exit" "$(tail -2 $O/shell.log)"
    kill -0 "$HPID" 2>/dev/null && ok "the compositor is still alive" || bad "the compositor died" ""
    echo "$pass passed, $fail failed"; kill "$HPID" 2>/dev/null; exit $((fail > 0))
}
contrast() { # INK(RRGGBB) X Y   WCAG contrast of an ink on the pixel there, times 100
    local under=$(grim -t ppm -g "$2,$3 1x1" - | tail -c 3 | od -An -tx1 | tr -d ' \n')
    awk -v a="$1" -v b="$under" 'function hex(c) { return index("0123456789abcdef", c) - 1 }
        function lin(s, i,  v) { v = (hex(substr(s, i, 1)) * 16 + hex(substr(s, i + 1, 1))) / 255; return v <= .04045 ? v / 12.92 : ((v + .055) / 1.055) ^ 2.4 }
        function lum(s) { return .2126 * lin(s, 1) + .7152 * lin(s, 3) + .0722 * lin(s, 5) }
        BEGIN { x = lum(a) + .05; y = lum(b) + .05; printf "%d", 100 * (x > y ? x / y : y / x) }'
}
readable() { local c=$(contrast "$2" "$3" "$4"); if (( c >= 500 )); then ok "$1: contrast $((c / 100)).$(printf %02d $((c % 100))):1"; else bad "$1" "contrast $c/100"; fi; } # LABEL INK X Y
