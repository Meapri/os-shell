# Sourced by every scene: the input method and the demo, called `d`.
INTO=d; THEME=${THEME:-light}
/tmp/hanul-ime 2> $O/ime.log & sleep .5
hyprctl eval 'hl.config({ misc = { enable_anr_dialog = false } })' > /dev/null
ln -sf /tmp/menus/os-shell-menus-demo /tmp/demo
start d demo --wallpaper "/tmp/papers/$THEME.png"; sleep .5; mark d; say d $THEME; inject move 300 5
# The sandbox has no shader cache, so the first surface takes a second
say d "open session"
for _ in $(seq 50); do say d "stats session" .1; recent d | grep -qE "presents=[1-9]" && break; done
say d "close session" .6
shot() { sleep "${2:-.7}"; grim "$O/$1.png"; echo "        $1.png"; }
# Two clicks 1.6 s apart without moving, looked at in between. A pointer is gone with the process that made it.
twice() { mark d; /tmp/bin/uiui-inject "$@" click sleep 1600 click & sleep .7; }
calls() { if grep -qE -- "$1" /tmp/fake/calls; then ok "$2"; else bad "$2" "wanted /$1/, got: $(tail -4 /tmp/fake/calls | tr '\n' ';')"; fi; }
# The panel's numbers as soon as it answers
stats() { say d "stats $1" .05; local i; for i in $(seq 40); do recent d | grep -q "^stats" && return; sleep .05; done; }
# On a busy machine a panel takes longer to get there, and so does what is typed into it
up() { local i; for i in $(seq 40); do stats $1; recent d | grep -qE "shown=1 mapped=1 glass=active.*presents=[1-9]" && break; sleep .1; done; sleep ${2:-.6}; } # PANEL [SECONDS]
typed() { local i; inject type "$2"; for i in $(seq 40); do say d "field $1" .1; recent d | grep -q "text=\\[$2\\]" && break; done; sleep .5; } # PANEL TEXT, all of it
hidden() { sleep .6; stats "$1"; saw d "shown=0 mapped=0 .*images=0" "$1 is hidden and holds no swapchain"; }
shown() { sleep .5; stats "$1"; saw d "shown=1 mapped=1 glass=active.*images=1" "$1 is up on the compositor's glass"; }
# No frames, no wakeups of the process
still() { # PANEL LABEL SECONDS
    local before after; stats $1; before=$(updates); rest d "$2" "${3:-3}"; stats $1; after=$(updates)
    if [[ $before =~ ^[0-9]+$ && $before == "$after" ]]; then ok "$2: 0 frames"; else bad "$2: 0 frames" "updates $before -> $after"; fi
}
updates() { recent d | sed -n 's/^stats .*updates=\([0-9]*\).*/\1/p' | tail -1; }
bye() {
    local n; for n in gl_errors rejected plates fill_failures; do is "the compositor's $n" "$(lumen $n)" 0; done
    say d quit .4; saw d "exit 0" "clean exit"; if grep -qE "failed|rror|terminate" $O/d.log; then bad "without errors" "$(grep -m3 -E 'failed|rror|terminate' $O/d.log)"; else ok "without errors"; fi
}
lumen() { hyprctl eval "local f = io.open('/tmp/lumen', 'w'); f:write(tostring(hl.plugin.lumen_glass.stats().$1)); f:close()" > /dev/null; cut -d. -f1 /tmp/lumen; }
# How many cards the compositor draws glass for right now
cards() { is "$2" "$(lumen active_cards)" "$1"; }
# The same over the next 0.6 s: once there is glass, never fewer cards than the pattern allows
steady() { # PATTERN LABEL
    local seen="" n end=$(($(date +%s%N) + 600000000))
    while (($(date +%s%N) < end)); do n=$(lumen active_cards); [ "$n" = 0 ] && [ -z "$seen" ] || seen+="$n "; done
    if [ -n "$seen" ] && ! tr ' ' '\n' <<< "$seen" | grep -vqxE "($1)?"; then ok "$2 ($(wc -w <<< "$seen") looks)"; else bad "$2" "wanted $1, saw: $seen"; fi
}
is() { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1" "wanted $3, got $2"; fi; }

# Where things are on the 1280 x 800 screen with the bar below, from the panels' own measures: `inject move $(at wifi) click`
FLOOR=$((800 - BAR_DEPTH - 8))
CONTROL_X=$((1280 - BAR_END - 312)) CONTROL_Y=$((FLOOR - 392)) # with a battery and a player
START_X=198 START_Y=$((FLOOR - 412))                            # all apps and a search; the pins may need less, see PINS
PINS_Y=${PINS_Y:-$((FLOOR - 298))}
at() { # NAME [INDEX [COUNT]]
    local x=$CONTROL_X y=$CONTROL_Y i=${2:-0} n=${3:-0} sx=$START_X sy=$START_Y
    case $1 in
        # The control center from its upper end down
        settings) echo $((x + 248)) $((y + 28)) ;;        session) echo $((x + 284)) $((y + 28)) ;;
        wifi) echo $((x + 130)) $((y + 93)) ;;            wifi-switch) echo $((x + 277)) $((y + 93)) ;;
        bluetooth) echo $((x + 130)) $((y + 131)) ;;      bluetooth-switch) echo $((x + 277)) $((y + 131)) ;;
        inbox) echo $((x + 130)) $((y + 169)) ;;          inbox-switch) echo $((x + 277)) $((y + 169)) ;;
        brightness) echo $((x + 52 + 207 * i / 100)) $((y + 212)) ;;  theme) echo $((x + 290)) $((y + 212)) ;;
        volume) echo $((x + 52 + 207 * i / 100)) $((y + 246)) ;;
        mute) echo $((x + 22)) $((y + 246)) ;;            output) echo $((x + 290)) $((y + 246)) ;;
        profile) echo $((x + 61 + 95 * i)) $((y + 288)) ;;
        previous) echo $((x + 227)) $((y + 340)) ;;       play) echo $((x + 257)) $((y + 340)) ;;  next) echo $((x + 287)) $((y + 340)) ;;
        # Its pages: a line with the switch and lines of 38; the outputs have no switch, notifications are taller
        back) echo $((x + 28)) $((y + 28)) ;;             rescan) echo $((x + 284)) $((y + 28)) ;;  notes-clear) echo $((x + 258)) $((y + 28)) ;;
        page-switch) echo $((x + 277)) $((y + 71)) ;;     item) echo $((x + 130)) $((y + 109 + 38 * i)) ;;
        choice-of-output) echo $((x + 130)) $((y + 71 + 38 * i)) ;;
        note) echo $((x + 130)) $((y + 121 + 63 * i)) ;;  note-close) echo $((x + 289)) $((y + 106 + 63 * i)) ;;
        # The start menu. Its foot never moves.
        field) echo $((sx + 170)) $((FLOOR - 41)) ;;      clear) echo $((sx + 361)) $((FLOOR - 41)) ;;
        start-settings) echo $((sx + 403)) $((FLOOR - 41)) ;; start-lock) echo $((sx + 445)) $((FLOOR - 41)) ;; start-power) echo $((sx + 487)) $((FLOOR - 41)) ;;
        turn) echo $((sx + 475)) $((PINS_Y + 34)) ;;      pin) echo $((sx + 64 + 80 * (i % 6))) $((PINS_Y + 86 + 80 * (i / 6))) ;;
        gap) echo $((sx + 260)) $((PINS_Y + 34)) ;;
        app) echo $((sx + 64 + 80 * (i % 6))) $((sy + 86 + 80 * (i / 6))) ;;
        result) echo $((sx + 190)) $((sy + 40 + 40 * i)) ;;
        action) echo $((sx + 62 + 100 * i)) $((FLOOR - 86)) ;;
        # In the middle of the screen
        row) echo 640 $((263 + 38 * i)) ;;                choice) echo 640 $((330 + 44 * i)) ;;
        # In the corner, each with one line of text
        toast) echo 1110 $((37 + 67 * i)) ;;              toast-close) echo 1251 $((28 + 67 * i)) ;;
        *) echo "no place $1" >&2 ;;
    esac
}
# So many points from there: `$(by 3 0 $(at wifi))`
by() { echo $(($3 + $1)) $(($4 + $2)); }
# Shift+Enter, which uiui-inject cannot type
shift_enter() { mark d; hyprctl dispatch 'hl.dsp.send_shortcut({ mods = "SHIFT", key = "Return" })' > /dev/null; sleep .3; }
