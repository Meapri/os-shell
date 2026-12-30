# Sourced by the scenes. The window is 920x620 points at 180,90, unless a scene moves it.
X=180 Y=90
# Nothing is timed here: a check waits until it holds, since the machine may be busy with other things.
until_() { local i; for i in $(seq "${TRIES:-50}"); do eval "$1" && return 0; sleep .1; done; return 1; }
settings() { rm -f /tmp/probe.in; start probe os-settings --stats "$@"; until_ 'grep -q "^presented" $O/probe.log'; sleep "${SETTLE:-.6}"; }
shot() { grim -g "$X,$Y 920x620" "$O/$1.png"; }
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
        if (( y > Y + 600 )); then inject move $((X + 560)) $((Y + 300)) move $((X + 561)) $((Y + 301)) wheel 2
        elif (( y < Y + 80 && ${2:-0} == 0 )); then inject move $((X + 560)) $((Y + 300)) move $((X + 561)) $((Y + 301)) wheel -2
        else break; fi
        sleep .5
    done
    inject move $(( ${at% *} - 1 )) $((y - 1)) move $at click; sleep "${AFTER:-.45}"
}
quit() { say probe quit .4; }
running() { kill -0 "$pid_probe" 2>/dev/null; }
yes_() { if until_ "$2"; then ok "$1"; else bad "$1" "$2"; fi; }
called() { local call=$1; if until_ 'grep -qxF -- "$call" /tmp/fake/calls'; then ok "${2:-$1}"; else bad "${2:-$1}" "calls: $(tail -4 /tmp/fake/calls | tr '\n' ';')"; fi; }
uncalled() { sleep .8; if grep -qE -- "$1" /tmp/fake/calls; then bad "$2" "$(grep -E -- "$1" /tmp/fake/calls | head -3)"; else ok "$2"; fi; }
option() { hyprctl -j getoption "$1" | tr -d ' \n'; }
says() { local line=$1; until_ 'say probe state .1; recent probe | grep -qE "$line"'; saw probe "$1" "$2"; }
