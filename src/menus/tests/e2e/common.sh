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
calls() { if grep -qE -- "$1" /tmp/fake/calls; then ok "$2"; else bad "$2" "wanted /$1/, got: $(tail -4 /tmp/fake/calls | tr '\n' ';')"; fi; }
# The panel's numbers as soon as it answers
stats() { say d "stats $1" .05; local i; for i in $(seq 40); do recent d | grep -q "^stats" && return; sleep .05; done; }
hidden() { sleep .6; stats "$1"; saw d "shown=0 mapped=0 .*images=0" "$1 is hidden and holds no swapchain"; }
shown() { sleep .5; stats "$1"; saw d "shown=1 mapped=1 glass=active.*images=1" "$1 is up on the compositor's glass"; }
# No frames, no wakeups of the process
still() { # PANEL LABEL SECONDS
    local before=$(stat d updates) after; rest d "$2" "${3:-3}"; after=$(stat d updates); expect "$2: 0 frames" "$((before == after))"
}
bye() { say d quit .4; saw d "exit 0" "clean exit"; if grep -qE "failed|rror|terminate" $O/d.log; then bad "without errors" "$(grep -m3 -E 'failed|rror|terminate' $O/d.log)"; else ok "without errors"; fi; }
# How many cards the compositor draws glass for right now
cards() {
    hyprctl eval 'local f = io.open("/tmp/cards", "w"); f:write(tostring(hl.plugin.lumen_glass.stats().active_cards)); f:close()' > /dev/null
    is "$2" "$(cut -d. -f1 /tmp/cards)" "$1"
}
is() { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1" "wanted $3, got $2"; fi; }
