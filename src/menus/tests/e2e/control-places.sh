# Control Center, 360 x 544, 12 above the bar and 16 from the end of the screen. Pictures start at 24, names at 56.
# What is not in the first view lies below it: `below` scrolls there and those places count from the lower end.
CONTROL_X=$((1280 - 16 - 360))
CONTROL_Y=$((800 - BAR_DEPTH - 12 - 544))
control_at() { # NAME [INDEX]   the origin may be overridden for a bar at another edge
    local x=$CONTROL_X y=$CONTROL_Y i=${2:-0}
    case $1 in
        settings) echo $((x + 326)) $((y + 35)) ;;
        wifi) echo $((x + 150)) $((y + 100)) ;;
        bluetooth) echo $((x + 150)) $((y + 156)) ;;
        wifi-switch) echo $((x + 272)) $((y + 100)) ;;
        bluetooth-switch) echo $((x + 272)) $((y + 156)) ;;
        brightness) echo $((x + 82 + 171 * i / 100)) $((y + 228)) ;;
        volume) echo $((x + 82 + 171 * i / 100)) $((y + 280)) ;;
        mute) echo $((x + 34)) $((y + 280)) ;;
        output) echo $((x + 150)) $((y + 324)) ;;
        appearance) echo $((x + 240 + 64 * i)) $((y + 388)) ;;
        power) echo $((x + 150)) $((y + 440)) ;;
        inbox) echo $((x + 150)) $((y + 500)) ;;
        # After `below`, with a player
        inbox-switch) echo $((x + 304)) $((y + 380)) ;;
        session) echo $((x + 150)) $((y + 424)) ;;
        previous) echo $((x + 246)) $((y + 492)) ;;
        play) echo $((x + 286)) $((y + 492)) ;;
        next) echo $((x + 326)) $((y + 492)) ;;
        # The pages: their switch comes first, then lines of 56, or of 88 for a short notification
        back) echo $((x + 34)) $((y + 35)) ;;
        rescan) echo $((x + 326)) $((y + 35)) ;;
        notes-clear) echo $((x + 300)) $((y + 35)) ;;
        page-switch) echo $((x + 304)) $((y + 100)) ;;
        item) echo $((x + 150)) $((y + 156 + 56 * i)) ;;
        choice) echo $((x + 150)) $((y + 100 + 56 * i)) ;; # a page without a switch
        note) echo $((x + 150)) $((y + 172 + 88 * i)) ;;
        note-close) echo $((x + 328)) $((y + 148 + 88 * i)) ;;
        *) return 1 ;;
    esac
}
below() { inject move $((CONTROL_X + 150)) $((CONTROL_Y + 340)) wheel ${1:-12}; sleep .7; }
above() { below -12; }

# The demo's bare "stats" reports Start. Always ask about Control Center,
# including when the surface is hidden. Both samples must exist.
control_still() {
    local before after
    stats control
    before=$(recent d | sed -n 's/^stats .*updates=\([0-9]*\).*/\1/p' | tail -1)
    rest d "$1" "${2:-3}"
    stats control
    after=$(recent d | sed -n 's/^stats .*updates=\([0-9]*\).*/\1/p' | tail -1)
    if [[ $before =~ ^[0-9]+$ && $before == "$after" ]]; then
        ok "$1: 0 frames"
    else
        bad "$1: 0 frames" "updates $before -> $after"
    fi
}
