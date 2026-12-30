# Every frame the compositor draws while something appears and leaves, looked at by uiui-record.
# KEEP=1 keeps the frames, as OUTDIR/NAME.raw. LANE runs a part of it: bar, menus, agent or overlays.
echo "Nothing flickers when it comes or goes${LANE:+: $LANE}"
glassed() { hyprctl repl "return hl.plugin.lumen_glass.stats().$1" | tail -1 | tr -d '"'; }
lane() { [ -z "${LANE:-}" ] || [ "$LANE" = "$1" ]; }
# A frame that comes late leaves its step to the next: twice the largest at most.
watch() { # NAME "X Y W H" SECONDS COMMAND...
    local name=$1 region=$2 seconds=$3 said rise jump; shift 3
    /tmp/bin/uiui-record $region $seconds ${KEEP:+$O/$name} > /tmp/$name.seen & local pid=$!
    until_ "grep -q recording /tmp/$name.seen"; sleep .05
    "$@" > /dev/null; wait $pid; said=$(tail -1 /tmp/$name.seen)
    rise=$(sed 's/.*rise=\([0-9.]*\).*/\1/' <<< "$said") jump=$(sed 's/.*jump=\([0-9.]*\).*/\1/' <<< "$said")
    if [[ $said =~ moved=[1-9] ]] && awk "BEGIN {exit !($rise < ${RISE:-0.4} && $jump < 2)}"; then ok "$name: $said"; else bad "$name" "$said"; fi
}
both() { # NAME "X Y W H" COMMAND [ARGS...]   opens and closes it, twice: the first time also makes its surface
    local name=$1 region=$2 n; shift 2
    for n in 1 2; do
        watch $name-in-$n "$region" ${LONG:-.8} ctl "$@"; [ $n = 2 ] || shot $name
        watch $name-out-$n "$region" .6 ctl "$@"; settle
    done
}
bar() { st '[.surfaces.bar.mapped, .surfaces.barSensor.mapped] | map(tostring) | join(" ")'; }
shell; window work "작업 창"; put work 100 60 1080 700; inject move 640 300
prefs() { echo "{\"version\":1,\"edge\":\"bottom\",\"autoHide\":$1,\"windowControlsCorner\":\"right\"}" > ~/.local/state/prefs.new; mv ~/.local/state/prefs.new ~/.local/state/quickshell-bar-prefs.json; }
if lane bar; then
    prefs true
    yes_ "the bar has left" '[ "$(bar)" = "false true" ]' bar; settle
    asked=$(glassed prepared)
    # Left of the pointer. What slides passes over dark and light, near the end picture and away from it: only a
    # jump tells. Glass that joined on the way made one of 2.7 to 3.9.
    for n in 1 2; do
        RISE=99 watch bar-in-$n "0 690 600 110" 1 /tmp/bin/uiui-inject move 640 700 move 640 799
        frames=$(frames bar); sleep 1.5
        is "it stays under a resting pointer, and at rest" "$(bar) $(( $(frames bar) - frames ))" "true false 0"
        inject move 640 300; watch bar-out-$n "0 690 600 110" 2.4 true
        yes_ "hidden again" '[ "$(bar)" = "false true" ]' bar; settle
    done
    is "the compositor was asked once for each time" $(( $(glassed prepared) - asked )) 2
    prefs false; yes_ "always there again" '[ "$(bar)" = "true false" ]' bar; settle
fi
if lane menus; then
    both start-menu "240 60 800 740" toggleStartMenu; both control-center "840 60 440 740" toggleControlCenter
    both launcher "240 60 800 640" toggleLauncher; both session-menu "0 0 1280 800" toggleSessionMenu
fi
if lane agent; then agentd; both quick-agent "700 60 500 700" toggleQuickAgent; LONG=1 both agent-hub "0 0 1280 800" toggleAgentHub; fi
if lane overlays; then
    # The first ring ever on a machine waits for its shaders to be compiled. They are kept on the disk from then on.
    ctl openSpatialRing 640 400 > /dev/null; sleep .8; ctl openSpatialRing 640 400 > /dev/null; settle
    gone TERM "a new start, the shaders are on the disk"; RUN=-warm; shell; settle
    both ring "400 160 480 480" openSpatialRing 640 400; LONG=1 both overview "0 0 1280 800" openOverview all
    settle; watch osd-in "400 600 480 200" .7 ctl volumeUp; watch osd-out "400 600 480 200" 2.6 true; settle
    watch toast-in "840 0 440 300" .8 notify-send -t 1500 "회의" "10분 뒤에 시작해요"; watch toast-out "840 0 440 300" 2.6 true; settle
fi
is "no plate, no error, nothing refused" "$(glassed plates) $(glassed gl_errors) $(glassed rejected) $(glassed fill_failures)" "0 0 0 0"
rest "afterwards" 5
clean
