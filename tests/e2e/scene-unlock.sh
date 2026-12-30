# From the lock screen to the desktop, as the compositor draws it: the real os-lock hands over to the shell.
# KEEP=1 keeps the frames, as OUTDIR/NAME.raw. LANE runs one part: docked-empty, docked-windows, hidden-empty,
# hidden-windows, face or alone. EDGE docks the bar to another edge.
echo "Unlocking into the desktop${LANE:+: $LANE}"
glassed() { hyprctl repl "return hl.plugin.lumen_glass.stats().$1" | tail -1 | tr -d '"'; }
locked() { hyprctl locked -j | grep -q true; }
bar() { st '[.surfaces.bar.mapped, .surfaces.barSensor.mapped] | map(tostring) | join(" ")'; }
prefs() { echo "{\"version\":1,\"edge\":\"${EDGE:-bottom}\",\"autoHide\":$1,\"windowControlsCorner\":\"right\"}" > ~/.local/state/prefs.new; mv ~/.local/state/prefs.new ~/.local/state/quickshell-bar-prefs.json; sleep .4; }
lane() { [ -z "${LANE:-}" ] || [[ "$LANE" == "$1" ]]; }
curtains() { hyprctl layers | grep -c 'namespace: os-lock-curtain'; }
# A lock that is cut off changes 35 to 48 % of the picture's way in one frame, a fade 6 to 17. A wallpaper that jumps back
# and forth rises by 4.5 to 6, the fade over a window by 1.6. Without KEEP it looks at the middle of the screen, from the
# clock to the power buttons.
unlock() { # NAME
    local name=$1 pid recorder said rise step film=/tmp/$1 region="560 30 160 740"
    [ -z "${KEEP:-}" ] || { film=$O/$name; region="0 0 1280 800"; }; local asked=$(glassed prepared)
    ~/.local/bin/os-lock --mock-password secret ${FACE:+--mock-lumen-id matched} > $O/$name-lock.log 2>&1 & pid=$!
    yes_ "$name: locked" locked; [ -n "${FACE:-}" ] || { sleep 1; settle; shot $name-locked; }
    local plates=$(glassed plates) # Locking over a window draws one frame of them, whatever comes later
    /tmp/bin/uiui-record $region ${LONG:-1.6} $film > /tmp/$name.seen & recorder=$!
    until_ "grep -q recording /tmp/$name.seen"; sleep .1
    [ -n "${FACE:-}" ] || /tmp/bin/uiui-inject type 'secret<Enter>' > /dev/null
    wait $pid; is "$name: os-lock ends" $? 0; locked && bad "$name: open" "still locked"
    is "$name: nothing of it stays" "$(curtains)" 0; is "$name: nor in its log" "$(cat $O/$name-lock.log)" ""
    is "$name: the bar is there" "$(bar)" "true false"
    wait $recorder; said=$(tail -1 /tmp/$name.seen); step=$(python3 -I /tmp/e2e/steps.py $film); [ -n "${KEEP:-}" ] || rm $film.raw
    is "$name: glass all the way" $(( $(glassed plates) - plates )) 0; rise=$(sed 's/.*rise=\([0-9.]*\).*/\1/' <<< "$said"); is "$name: no cut, and nothing goes back" "$(awk "BEGIN {print ($step < 25 && $rise < 3)}")" 1
    echo "        $said, $step % in one frame, glass prepared $(( $(glassed prepared) - asked )) times"
}
work() { window work "작업 창" "$([ "${THEME:-light}" = light ] && echo light)"; put work 100 60 1080 660; inject move 640 300; settle; }
shell; inject move 640 300; settle
if lane docked-empty; then [ -z "${EDGE:-}" ] || prefs false; unlock docked-empty; settle; shot docked-empty; rest "docked-empty" 3; fi
if lane hidden-empty; then prefs true; unlock hidden-empty; sleep 1.5; settle; shot hidden-empty; rest "hidden-empty" 3; prefs false; fi
if lane docked-windows || lane hidden-windows; then work; fi
if lane docked-windows; then unlock docked-windows; rest "docked-windows" 3; fi
if lane hidden-windows; then
    prefs true; yes_ "the bar has left" '[ "$(bar)" = "false true" ]' bar; settle
    LONG=3.4 unlock hidden-windows; yes_ "hidden-windows: the bar has left again" '[ "$(bar)" = "false true" ]' bar; rest "hidden-windows" 3
fi
if lane face; then
    [ -z "${LANE:-}" ] || { work; prefs true; settle; }
    FACE=1 LONG=3.6 unlock face; yes_ "face: the bar has left again" '[ "$(bar)" = "false true" ]' bar
fi
if lane alone; then # the shell got ready, and nobody ever opened the lock
    [ -z "${LANE:-}" ] || { work; prefs true; settle; }
    do_ revealDesktop prepare; sleep .2; is "getting ready maps the bar" "$(bar)" "true false"; sleep 2.2; settle; shot alone
    is "nonsense is refused" "$(ctl revealDesktop now 2>&1)" "error usage: revealDesktop [prepare]"
    do_ revealDesktop; yes_ "and the bar leaves in the end" '[ "$(bar)" = "false true" ]' bar; rest "alone" 3
fi
is "no error, nothing refused" "$(glassed gl_errors) $(glassed rejected) $(glassed fill_failures)" "0 0 0"
clean
