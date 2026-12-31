# Glass and ink follow what is behind them: THEME=dark puts everything over a white page, THEME=light over a black one.
if [ "$THEME" = dark ]; then PAGE=ffffff IS=light INK=dark NAME=dark-theme-over-white; else PAGE=000000 IS=dark INK=light NAME=light-theme-over-black; fi
echo "The $THEME theme over a #$PAGE page"
hyprctl eval 'hl.plugin.lumen_glass.configure({ enabled = true, budget_mib = 32, adaptive = true })' > /dev/null # also where the desktop has it off
agentd; shell
glassed() { hyprctl repl "return hl.plugin.lumen_glass.stats().$1" | tail -1 | tr -d '"' | cut -d. -f1; }
looks() { st ".surfaces.$1.appearance"; }
page() { # opens a page as large as the screen
    DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent kitty --config NONE --class page --title page -o background=#$PAGE -o cursor_blink_interval=0 \
        -o update_check_interval=0 -o confirm_os_window_close=0 sh -c 'printf "\033[?25l"; exec sleep 600' > /dev/null 2>&1 & PAGE_PID=$!
    until_ '[ -n "$(address page)" ]'; put page 0 0 1280 800; sleep .5
}
least=99
reads() { # LABEL X Y W H   the line of text in this box of the last picture, in pixels
    local r=$(python3 -I /tmp/e2e/contrast.py $O/$last.png $INK $2 $3 $4 $5); expect "$1: $r:1" "$(echo "$r >= 4.5" | bc)"
    (( $(echo "$r < $least" | bc) )) && least=$r
}
look() { last=$1; shot $1; }
adapts() { yes_ "$1 is $IS, on the compositor's glass" '[ "$(looks '$1') $(glass '$1')" = "'"$IS"' active" ]' "looks $1"; sleep "${2:-.5}"; }
quiet() { # LABEL   nothing at all in 5 s, but for the clock's tick: neither here nor in the compositor's glass
    local n a b; settle; clear_of_minute 12; a=; for n in frames wakeups luma_reads finish d2; do a+="$n=$(glassed $n) "; done
    rest "$1" 5
    b=; for n in frames wakeups luma_reads finish d2; do b+="$n=$(glassed $n) "; done
    is "$1, the plugin" "$b timers=$(glassed timers) gl_errors=$(glassed gl_errors)" "$a timers=0 gl_errors=0"
}

is "over the wallpaper the theme decides" "$(looks bar)" "$THEME"
flips=$(glassed adaptive_flips); page; adapts bar
expect "the bar's glass turned once" $(( $(glassed adaptive_flips) - flips == 1 ))
is "the desktop's theme is what it was" "$(st .theme)" "$THEME"

do_ toggleStartMenu; adapts startMenu .9; look $NAME-bar-start
reads "clock" 1782 1141 78 21; reads "battery" 1688 1151 40 20; reads "a pinned app" 532 659 58 22; reads "the user" 1198 1062 38 25
sleep 10.5; quiet "bar and start menu" # the caret of its field blinks for ten seconds
do_ toggleStartMenu; sleep .4
do_ toggleControlCenter; adapts controlCenter; do_ volumeUp; adapts osd .4; look $NAME-cc-osd
reads "OSD, its title" 843 920 40 24; reads "OSD, its value" 1077 921 47 22; reads "control center, battery" 1483 625 48 22; reads "a fader" 1441 943 36 22
echo " The page goes under the open panel, and the theme changes over it"
kill $PAGE_PID; yes_ "both return to the theme" '[ "$(looks controlCenter) $(looks bar)" = "$THEME $THEME" ]' "looks controlCenter"
page; adapts controlCenter; theme $IS; is "a theme that agrees" "$(looks controlCenter)" $IS; theme $THEME; is "and one that does not" "$(looks controlCenter)" $IS
do_ toggleControlCenter; sleep .4

echo " Everything else on glass, made when it first opens"
do_ toggleLauncher; adapts launcher; look $NAME-launcher; do_ toggleLauncher; sleep .3
do_ toggleSessionMenu; adapts sessionMenu; look $NAME-session; do_ toggleSessionMenu; sleep .3
do_ openOverview all; adapts overview .8; look $NAME-overview; do_ openOverview all; sleep .4
do_ openSpatialRing 640 400; adapts spatialRing; look $NAME-ring; inject type '<Esc>'; sleep .4
do_ setSnapPreview left; adapts snapPreview; look $NAME-snap; do_ setSnapPreview none
AFTER=.5 inject move 590 772 press right release right; adapts barMenu; look $NAME-bar-menu; inject type '<Esc>'; sleep .4; inject move 640 300
notify-send -t 9000 "회의" "10분 뒤에 시작해요"; adapts notifications
do_ toggleQuickAgent; sleep 1; look $NAME-quick-agent; reads "a toast's title" 1507 33 37 23; reads "Quick Agent, its name" 557 214 89 25; do_ toggleQuickAgent; sleep .4
do_ toggleAgentHub; sleep 1; look $NAME-agent-hub; reads "Agent Hub, its title" 205 130 80 26; do_ toggleAgentHub; sleep .4
window work "작업 창"; put work 300 100 600 400; do_ parkActiveToBubble; adapts bubbles; look $NAME-bubbles; do_ popLastBubble; sleep .4
echo "        least contrast of primary ink: $least:1"
is "no error, nothing refused" "$(glassed gl_errors) $(glassed rejected) $(glassed plates) $(glassed fill_failures)" "0 0 0 0"
until_ '[ "$(st .toasts)$(st .surfaces.notifications.mapped)" = 0false ]'; quiet "all closed again"
clean
