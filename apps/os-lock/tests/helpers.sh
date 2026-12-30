# Sourced by the scenes. The preview fills the 1280x800 output.
until_() { local i; for i in $(seq "${TRIES:-50}"); do eval "$1" && return 0; sleep .1; done; return 1; }
yes_() { if until_ "$2"; then ok "$1"; else bad "$1" "$2"; fi; }
# lib.sh talks to the process called "probe"
lock() { rm -f /tmp/probe.in; start probe os-lock-preview --stats "$@"; until_ '(( $(stat probe presents) > 0 ))'; sleep 1; }
says() { local line=$1; until_ 'say probe state .1; recent probe | grep -qE "$line"'; saw probe "$1" "$2"; }
shot() { grim "$O/$1.png"; }
theme() { echo "$1" > ~/.local/state/system-theme.new; mv ~/.local/state/system-theme.new ~/.local/state/system-theme; }
press() { # CONTROL
    local at; say probe controls .15
    at=$(recent probe | awk -F'|' -v n="$1" '$1 == "control" && $2 == n {print $3, $4; exit}')
    [ -n "$at" ] || { bad "press $1" "no such control"; return; }
    inject move $(( ${at% *} - 1 )) ${at#* } move $at click
}
# The power buttons lie behind one
open_power() { press power/menu; sleep .4; }
away() { inject move 620 330 move 640 340; }
play() { python3 /tmp/tests/fake_player.py /tmp/cover.png > "$O/player.log" 2>&1 & PLAYER=$!; }
[ -e /tmp/cover.png ] || rsvg-convert /tmp/tests/cover.svg -o /tmp/cover.png
# Not across a minute, when the clock is meant to draw
settle_minute() { local s=$(date +%-S); (( s > ${1:-50} )) && sleep $((61 - s)); return 0; }
still() { # LABEL   no frame, wakeup or CPU time for three seconds
    settle_minute 53; local a b; a=$(stat probe presents); rest probe "$1" 3; b=$(stat probe presents)
    expect "$1: 0 frames in 3 s (presents $a, then $b)" "$a == $b && $a > 0"
}
refuses() { # LABEL   types a wrong password, and follows the arrow at the end of the capsule, in pixels of the output. Dark only.
    inject type 'n'; sleep .7
    /tmp/bin/uiui-record 704 718 48 38 1.8 $O/refuse > /dev/null & sleep .3; inject type 'ope<Enter>'; wait $!
    python3 - $O/refuse.raw > $O/refuse-edges.txt <<'P'
import sys
W, H = 72, 57
data = open(sys.argv[1], "rb").read()
frames = [data[i:i + W * H * 4] for i in range(0, len(data), W * H * 4)]
print(*[next((x for x in range(W) if any(f[(y * W + x) * 4 + 1] > 130 for y in range(20, 37))), 0) if any(f) else 0 for f in frames])
P
    local low high
    read -r low high <<< "$(tr ' ' '\n' < $O/refuse-edges.txt | awk '$1 > 0 {if (!lo || $1 < lo) lo = $1; if ($1 > hi) hi = $1} END {print lo, hi}')"
    echo "        the arrow's circle begins between $low and $high px"
    expect "$1" "${high:-0} - ${low:-9} <= 1 && ${low:-0} > 0"
    rm $O/refuse.raw
}
contrast() { # NAME   the picture, and the same one without its writing
    shot "$1"; say probe bare .3; grim "$O/$1-bare.png"; say probe inked .3
}
