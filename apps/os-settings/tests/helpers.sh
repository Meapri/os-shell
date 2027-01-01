# Sourced by the scenes. The window is 880x600 points at 200,100, unless a scene moves it.
X=200 Y=100 H=600
# A mouse and a keyboard that stay. Every `inject` brings its own and takes it away again; were those the only ones, the
# app would have to bind a new wl_pointer within 50 ms each time, and what it misses until then the compositor drops.
/tmp/bin/uiui-inject type "" move 60 770 sleep 100000000 & sleep .3
# Nothing is timed here: a check waits until it holds, since the machine may be busy with other things.
until_() { local i; for i in $(seq "${TRIES:-50}"); do eval "$1" && return 0; sleep .1; done; return 1; }
settings() { rm -f /tmp/probe.in; start probe os-settings --stats "$@"; TRIES=150 until_ 'grep -q "^presented" $O/probe.log' || bad "the window appears" "$(tail -2 $O/probe.log)"; sleep "${SETTLE:-.6}"; }
shot() { grim -g "$X,$Y 880x600" "$O/$1.png"; }
away() { inject move 60 770 move 40 760; }
# Where a control is, in the output's coordinates
where() { say probe controls .15; recent probe | awk -F'|' -v n="$1" -v x=$X -v y=$Y '$1 == "control" && $2 == n {print $3 + x, $4 + y; exit}'; }
# Scrolls until the control can be seen, then clicks it
press() {
    local at y i name=$1
    for i in 1 2 3 4 5 6 7 8; do
        # Rows may still be arriving and move it: two equal answers in a row
        until_ 'at=$(where "$name"); [ -n "$at" ] && [ "$at" = "$(where "$name")" ]' || at=
        [ -n "$at" ] || { bad "press $1" "no such control"; return; }
        y=${at#* }
        if (( y > Y + H - 20 )); then inject move $((X + 500)) $((Y + 300)) move $((X + 501)) $((Y + 301)) wheel 2
        elif (( y < Y + 70 && ${2:-0} == 0 )); then inject move $((X + 500)) $((Y + 300)) move $((X + 501)) $((Y + 301)) wheel -2
        else break; fi
        sleep .5
    done
    inject move $(( ${at% *} - 1 )) $((y - 1)) move $at click; sleep "${AFTER:-.45}"
}
# The next one must not find the last one on its way out
quit() { say probe quit .4; TRIES=100 until_ "! running"; }
running() { kill -0 "$pid_probe" 2>/dev/null; }
yes_() { if until_ "$2"; then ok "$1"; else bad "$1" "$2"; fi; }
called() { local call=$1; if until_ 'grep -qxF -- "$call" /tmp/fake/calls'; then ok "${2:-$1}"; else bad "${2:-$1}" "calls: $(tail -4 /tmp/fake/calls | tr '\n' ';')"; fi; }
uncalled() { sleep .8; if grep -qE -- "$1" /tmp/fake/calls; then bad "$2" "$(grep -E -- "$1" /tmp/fake/calls | head -3)"; else ok "$2"; fi; }
option() { hyprctl -j getoption "$1" | tr -d ' \n'; }
says() { local line=$1; until_ 'say probe state .1; recent probe | grep -qE "$line"'; saw probe "$1" "$2"; }
