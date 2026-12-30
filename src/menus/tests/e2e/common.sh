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
    local before=$(stat d updates) after; rest d "$2" "${3:-3}"; after=$(stat d updates); expect "$2: 0 frames" "$((before == after))"
}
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
DECK=$((1280 - BAR_END - 372)) FLOOR=$((800 - BAR_DEPTH - 8)) START=$(((1280 - 648) / 2)) CANVAS=$((800 - BAR_DEPTH - 8 - 452))
at() { # NAME [INDEX [COUNT]]
    local x=$DECK y=$((FLOOR - 424)) i=${2:-0} n=${3:-5} sx=$START sy=$CANVAS
    case $1 in
        # The control center (372 x 424 with a player), from its upper end down
        settings) echo $((x + 310)) $((y + 26)) ;;        session) echo $((x + 348)) $((y + 26)) ;;
        wifi-switch) echo $((x + 70)) $((y + 84)) ;;      wifi) echo $((x + 161)) $((y + 84)) ;;
        bluetooth-switch) echo $((x + 252)) $((y + 84)) ;; bluetooth) echo $((x + 343)) $((y + 84)) ;;
        inbox-switch) echo $((x + 95)) $((y + 156)) ;;
        power) echo $((x + 252)) $((y + 156)) ;;          power-page) echo $((x + 343)) $((y + 156)) ;;
        brightness) echo $((x + 50 + 254 * i / 100)) $((y + 216)) ;;
        theme) echo $((x + 344)) $((y + 216)) ;;
        volume) echo $((x + 50 + 254 * i / 100)) $((y + 264)) ;;
        mute) echo $((x + 28)) $((y + 264)) ;;            output) echo $((x + 344)) $((y + 264)) ;;
        play) echo $((x + 302)) $((y + 326)) ;;           next) echo $((x + 338)) $((y + 326)) ;;
        inbox) echo $((x + 186)) $((y + 392)) ;;
        # Its pages: a header of 52 and COUNT rows of 44, or of 60 for notifications, and 10
        back) echo $((x + 26)) $((FLOOR - 62 - 44 * n + 26)) ;;     page-switch) echo $((x + 336)) $((FLOOR - 62 - 44 * n + 26)) ;;
        item) echo $((x + 150)) $((FLOOR - 10 - 44 * (n - i) + 22)) ;;
        note) local h=$((62 + 60 * n)); [ $h -gt 442 ] && h=442; echo $((x + 160)) $((FLOOR - h + 52 + 60 * i + 34)) ;;
        note-close) local h=$((62 + 60 * n)); [ $h -gt 442 ] && h=442; echo $((x + 346)) $((FLOOR - h + 52 + 60 * i + 18)) ;;
        notes-clear) local h=$((62 + 60 * n)); [ $h -gt 442 ] && h=442; echo $((x + 255)) $((FLOOR - h + 26)) ;;
        # The start menu (648 x 452)
        start-settings) echo $((sx + 522)) $((sy + 32)) ;; start-lock) echo $((sx + 570)) $((sy + 32)) ;;
        start-power) echo $((sx + 618)) $((sy + 32)) ;;    clear) echo $((sx + 468)) $((sy + 32)) ;;
        pin) echo $((sx + 59 + 106 * (i % 6))) $((sy + 117 + 102 * (i / 6))) ;;
        gap) echo $((sx + 59)) $((sy + 168)) ;;
        result) echo $((sx + 220)) $((sy + 94 + 44 * i)) ;;
        # Below COUNT results
        ask) echo $((sx + 220)) $((sy + 94 + (n > 0 ? 16 : 0) + 44 * n)) ;;
        action) echo $((sx + 60 + 105 * i)) $((sy + 164 + 44 * n)) ;;
        # In the middle of the screen
        row) echo 640 $((258 + 44 * i)) ;;                 choice) echo 640 $((296 + 48 * i + (i > 1 ? 16 : 0))) ;;
        # In the corner
        toast) echo 1090 $((40 + 73 * i)) ;;               toast-close) echo 1248 $((32 + 73 * i)) ;;
        *) echo "no place $1" >&2 ;;
    esac
}
# So many points from there: `$(by 3 0 $(at wifi))`
by() { echo $(($3 + $1)) $(($4 + $2)); }
# Shift+Enter, which uiui-inject cannot type
shift_enter() { mark d; hyprctl dispatch 'hl.dsp.send_shortcut({ mods = "SHIFT", key = "Return" })' > /dev/null; sleep .3; }
