# Dedicated verification of taskbar window thumbnail preview (Aero Peek)
# LANE runs a part of it, or some: cards,motion,races,focus,edges. With a sandbox each they can run side by side.
echo "Bar Window Preview (Aero Peek)${LANE:+: $LANE}"
glassed() { hyprctl repl "return hl.plugin.lumen_glass.stats().$1" | tail -1 | tr -d '"'; }
lane() { [[ -z "${LANE:-}" || ",$LANE," = *",$1,"* ]]; }
part() { grim -g "$2" "$O/$1.png"; }
preview() { st .surfaces.barPreview.mapped; }
surface() { hyprctl -j layers | jq -r '[.. | objects | select(.namespace? == "os-bar-preview") | "\(.x) \(.y) \(.w) \(.h)"] | join(" ")'; }
kitties() { hyprctl -j clients | jq -r 'map(select(.class == "kitty")) | length'; }
titled() { hyprctl -j clients | jq -r --arg t "$1" 'map(select(.title == $t))[0].address // ""'; }
active() { hyprctl -j activewindow | jq -r '.address // ""'; }
ghosts() { hyprctl -j clients | jq -r '[.[] | select((.tags // []) | index("aero-peek-ghost"))] | length'; }
ghosted() { hyprctl -j clients | jq -r --arg a "$1" 'map(select(.address == $a))[0].tags // [] | index("aero-peek-ghost") != null'; }
luma() { grim -g "$1,$2 40x40" -t ppm - | python3 -c 'import sys; d=sys.stdin.buffer.read(); h=0
for _ in range(3): h=d.index(b"\n",h)+1
p=d[h:]; n=len(p)//3; print(int(sum(p[i]*0.299+p[i+1]*0.587+p[i+2]*0.114 for i in range(0,n*3,3))/max(n,1)))'; }
hover() { inject move "$@"; until_ '[ "$(preview)" = true ]'; sleep .15; } # and it is there
# One that opens where a big one was may come up maximized, and then stays where it is. And with a maximized window about, one
# that comes out of the bubble gets no focus at all, with or without a preview: that is not what is looked at here.
plain() {
    for w in $(hyprctl -j clients | jq -r '.[] | select(.fullscreen != 0) | .address'); do
        hyprctl dispatch "hl.dsp.window.fullscreen_state({ internal = 0, client = 0, action = \"set\", window = \"address:$w\" })" > /dev/null; done; sleep .1
}
away() { inject move 640 300; yes_ "${1:-it closes when the pointer leaves}" '[ "$(preview)" = false ]'; }
nothing_left() { is "$1" "$(grim -g "300,560 680x192" -t ppm - | md5sum)" "$bare"; } # neither glass nor a tooltip over the bar
DOLPHIN=603 KITTY=639 EDITOR_X=675 FIREFOX=567 Y=772
[ "${LANE:-}" = focus ] || [ "${LANE:-}" = races ] || agentd
shell
window org.gnome.TextEditor "회의 메모" light; put org.gnome.TextEditor 640 60 580 430
window kitty "프로젝트 셸"; put kitty 90 130 660 420
inject move 640 300; settle

if lane cards; then
    echo " Cards"
    inject move $FIREFOX $Y; sleep .6
    is "non-running app keeps text tooltip" "$(preview)" false
    inject move $KITTY $Y; sleep .8
    is "single-window preview opens" "$(preview)" true
    is "preview is compositor glass" "$(glass barPreview)" active
    part preview-1win "400,520 480x280"
    rest "while single-window preview rests" 3

    away "preview closes on leave"
    window kitty "두 번째 터미널"; put kitty 260 200 540 340
    first=$(titled "프로젝트 셸") second=$(titled "두 번째 터미널")
    # Focus second window first so we can test clicking first window card
    hyprctl dispatch "hl.dsp.focus({ window = \"address:$second\" })" > /dev/null; sleep .2
    inject move $KITTY $Y; sleep .8
    is "two-window preview opens" "$(preview)" true
    is "two-window preview is glass" "$(glass barPreview)" active
    part preview-2win "340,520 600x280"

    # From the bar over the gap into the left card
    bg_luma_before=$(luma 1020 220)
    inject move $KITTY 750 move 530 660; sleep .5
    is "preview stays open when pointer enters card" "$(preview)" true
    is "aero peek ghosts other windows, not the hovered card" "$(ghosts) $(ghosted "$first")" "2 false"
    is "aero peek does not steal keyboard focus" "$(active)" "$second"
    bg_luma_peek=$(luma 1020 220)
    expect "aero peek visibly ghosts overlapping window ($bg_luma_before -> $bg_luma_peek)" "$(( bg_luma_peek - bg_luma_before > 80 ))"
    shot aero-peek-window
    part preview-2win-hover "340,520 600x280"
    rest "while hovering card inside preview" 3
    inject move $KITTY 748; sleep .7
    is "and while it rests in the gap to the bar" "$(preview)" true
    is "leaving card into gap ends aero peek cleanly" "$(ghosts)" 0

    inject move 530 660; sleep .35
    is "re-entering card peeks again before click" "$(ghosts)" 2
    inject click; sleep .5
    is "clicking preview card focuses that window" "$(active)" "$first"
    is "clicking preview card closes preview" "$(preview)" false
    is "clicking while peeking leaves zero ghosts" "$(ghosts)" 0

    inject move $KITTY $Y; sleep .8
    is "preview reopens cleanly" "$(preview)" true
    # The right card spans roughly x=641..845, y=593..739, with its close button around (832, 606)
    inject move $KITTY 750 move 742 666; sleep .25
    inject move 832 606; sleep .3
    part preview-close-hover "340,520 600x280"
    inject click; sleep .7
    is "close button closes second window" "$(kitties)" 1
    is "preview stays open with remaining window" "$(preview)" true
    part preview-after-close "400,520 480x280"
    away "preview closes after leaving"; sleep .3

    # Show Desktop corner Aero Peek: ghosts all mapped windows on hover, restores cleanly on leave
    kit_luma_before=$(luma 400 380)
    inject move 1278 $Y; sleep .6
    is "desktop corner aero peek ghosts all mapped windows" "$(ghosts)" 2
    kit_luma_desk=$(luma 400 380)
    expect "desktop corner aero peek visibly reveals wallpaper ($kit_luma_before -> $kit_luma_desk)" "$(( kit_luma_desk - kit_luma_before > 80 ))"
    shot aero-peek-desktop
    inject move 640 300; sleep .4
    is "leaving desktop corner restores all windows" "$(ghosts)" 0
    kit_luma_after=$(luma 400 380)
    expect "desktop corner restore brings window back ($kit_luma_after)" "$(( kit_luma_desk - kit_luma_after > 80 ))"
    rest "after preview and desktop aero peek" 3
fi

if lane motion; then
    echo " Motion"
    # Every frame the compositor draws, looked at by uiui-record: see scene-appear.sh
    watch() { # NAME SECONDS LARGEST-RISE INJECT...
        local name=$1 seconds=$2 most=$3 said rise jump; shift 3
        /tmp/bin/uiui-record 200 560 880 192 $seconds ${KEEP:+$O/$name} > /tmp/$name.seen & local pid=$!
        until_ "grep -q recording /tmp/$name.seen"; sleep .05
        /tmp/bin/uiui-inject "$@"; wait $pid; said=$(tail -1 /tmp/$name.seen)
        rise=$(sed 's/.*rise=\([0-9.]*\).*/\1/' <<< "$said") jump=$(sed 's/.*jump=\([0-9.]*\).*/\1/' <<< "$said")
        moved=$(sed 's/.*moved=\([0-9]*\).*/\1/' <<< "$said")
        if awk "BEGIN {exit !($moved >= ${LEAST:-6} && $rise <= $most && $jump < 2)}"; then ok "$name: $said"; else bad "$name" "$said"; fi
    }
    window kitty "두 번째 터미널"; plain; for w in "프로젝트 셸" "두 번째 터미널"; do # above what is looked at
        hyprctl dispatch "hl.dsp.window.resize({ x = 660, y = 360, window = \"address:$(titled "$w")\" })" > /dev/null
        hyprctl dispatch "hl.dsp.window.move({ x = 90, y = 130, window = \"address:$(titled "$w")\" })" > /dev/null; done
    inject move 640 300; sleep .7; settle # Hyprland moves them too
    bare=$(grim -g "300,560 680x192" -t ppm - | md5sum)
    watch open 1.2 .4 move $KITTY $((Y - 1)) move $KITTY $Y
    at=$(surface) asked=$(glassed prepared)
    is "its surface spans the bar's side" "$at" "0 588 1280 164"
    watch to-the-next-app .9 .4 move $EDITOR_X $Y
    part preview-next-app "400,520 480x280"
    watch and-back .9 .4 move $KITTY $Y
    # A sweep goes to and fro, so the picture does too: here only a jump tells
    watch sweep 1.4 99 move $EDITOR_X $Y sleep 90 move $KITTY $Y sleep 90 move $EDITOR_X $Y sleep 90 move $KITTY $Y sleep 30 move $EDITOR_X $Y sleep 90 move $KITTY $Y
    settle
    # Over an icon without windows, which is no reason to go. Then long enough there for it to fade, and back.
    LEAST=0 watch "passing-by" .8 .4 move $KITTY 771 move $DOLPHIN $Y sleep 15 move $KITTY $Y; is "it is open" "$(preview)" true
    for wait in 70 90; do watch "back-after-$wait-ms" 1 99 move $FIREFOX $Y sleep $wait move $KITTY $Y; is "it is open" "$(preview)" true; done
    settle; part preview-after-sweep "340,520 600x280"
    is "all that with one surface, never configured anew, and one handshake" "$(surface) $(( $(glassed prepared) - asked ))" "$at 0"
    inject move $KITTY 750 move 832 606; sleep .4
    watch a-card-goes .9 .4 click
    is "that did not take another surface either" "$(surface) $(( $(glassed prepared) - asked ))" "$at 0"
    is "one window is left" "$(kitties) $(preview)" "1 true"
    watch close .9 .4 move 1100 400
    yes_ "it is closed" '[ "$(preview)" = false ]'; settle; nothing_left "nothing is left of it"
fi

if lane races; then
    echo " Races"
    for n in 2 3 4; do window kitty "터미널 $n"; done; plain; put kitty 90 130 660 420; inject move 640 300; settle
    bare=$(grim -g "300,560 680x192" -t ppm - | md5sum)
    sweep=(); for n in 1 2 3; do for x in 567 603 639 675 711 675 639 603; do sweep+=(move $x $Y sleep $((n * 25))); done; done
    inject "${sweep[@]}" move 640 300; sleep .6
    is "after sweeps over all icons nothing stays" "$(preview)" false; nothing_left "no tooltip either"

    hover $KITTY $Y; is "open" "$(preview)" true; part preview-4win "180,520 920x280"
    # A hand on its way from the icon to the outer card, over the icons beside it
    inject move 648 769 sleep 40 move 660 764 sleep 50 move 672 760 sleep 50 move 684 756 sleep 50 move 696 752 sleep 50 \
        move 720 747 sleep 60 move 760 730 sleep 60 move 860 690 sleep 60 move 980 660; sleep .5
    is "diagonally to the outer card: still these windows" "$(preview)" true; part preview-diagonal "180,520 920x280"
    inject move 300 660; sleep .4; is "and across all of them" "$(preview)" true
    inject move 300 500; sleep .25; is "straight out of it: closed promptly" "$(preview)" false
    hover $KITTY $Y; inject move 1180 $Y; sleep .3; is "along the bar: closed promptly too" "$(preview)" false; inject move 640 300; sleep .5

    shut() { inject move 640 300; inject type '<Esc>'; TRIES=4 until_ '[ -z "$(open_)" ]' || do_ $1; until_ '[ -z "$(open_)" ]'; sleep .2; }
    for panel in toggleStartMenu toggleControlCenter toggleLauncher "openOverview all" "openSpatialRing 640 400" toggleQuickAgent toggleSessionMenu; do
        hover $KITTY 771 move $KITTY $Y; before=$(preview)
        do_ $panel; TRIES=4 until_ '[ "$(preview)" = false ]'; over=$(preview); inject move $KITTY 771; sleep .45
        is "${panel%% *}: open before, gone with it, and not back over it" "$before $over $(preview)" "true false false"
        shut "$panel"
        inject move $KITTY $Y; do_ $panel; sleep .5; is "${panel%% *}: not when it was still to come" "$(preview)" false
        shut "$panel"
    done
    settle

    hover $KITTY $Y; inject click; sleep .7; is "a click on the icon closes it, and it stays away" "$(preview)" false
    inject move 640 300; sleep .5; hover $KITTY $Y; is "until the pointer comes again" "$(preview)" true
    inject press right release right; sleep .5; is "a right click brings the menu instead" "$(preview) $(st .surfaces.barMenu.mapped)" "false true"
    inject type '<Esc>'; inject move 640 300; sleep .5

    # Two clicks on one spot, and the cards move in between
    had=$(kitties); hover $KITTY $Y; inject move $KITTY 750 move 1044 606; sleep .3
    inject click sleep 60 click sleep 60 click; sleep .8
    is "three fast clicks on a close button close one window" "$(kitties) $(preview)" "$((had - 1)) true"
    inject move 740 660; sleep .3; inject press middle release middle sleep 30 press middle release middle; sleep .8
    is "a middle click closes one as well" "$(kitties) $(preview)" "$((had - 2)) true"
    hyprctl dispatch "hl.dsp.window.close({ window = \"address:$(address kitty)\" })" > /dev/null; sleep .7
    is "one that closes by itself leaves the rest" "$(kitties) $(preview)" "$((had - 3)) true"
    hyprctl dispatch "hl.dsp.window.close({ window = \"address:$(address kitty)\" })" > /dev/null; sleep .7
    is "and the last one takes the preview along" "$(kitties) $(preview)" "0 false"
    inject move 640 300; sleep .6; bare=$(grim -g "300,560 680x192" -t ppm - | md5sum)

    # Its title changes all the time, and each change brings the preview up to date
    DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent kitty --config NONE --class kitty -o confirm_os_window_close=0 \
        sh -c 'n=0; while :; do n=$((n + 1)); printf "\033]2;줄 %d\007" $n; sleep .05; done' > /dev/null 2>&1 &
    until_ '[ "$(kitties)" = 1 ]'; sleep .6; hover $KITTY $Y; is "a window with a busy title" "$(preview)" true
    inject move 640 300; sleep .4; is "cannot hold it open" "$(preview)" false
    hyprctl dispatch "hl.dsp.window.close({ window = \"address:$(address kitty)\" })" > /dev/null; until_ '[ "$(kitties)" = 0 ]'
    sleep .5; nothing_left "nothing is left of it"
    [ -z "${LANE:-}" ] || rest "after all that" 3 # else at the end
fi

if lane focus; then
    echo " Focus"
    [ -n "$(titled "프로젝트 셸")" ] || { window kitty "프로젝트 셸"; put kitty 90 130 660 420; } # the races close it
    window kitty "다른 공간"; window work "뒤에 있는 창"; plain; put work 100 540 1080 200
    shelf=$(titled "다른 공간") here=$(titled "프로젝트 셸")
    hyprctl dispatch "hl.dsp.window.move({ workspace = 2, follow = false, window = \"address:$shelf\" })" > /dev/null; sleep .5
    hyprctl dispatch "hl.dsp.focus({ window = \"address:$(address work)\" })" > /dev/null; inject move 640 300; sleep .4
    watch_focus() { python3 -Ic 'import os, socket
s = socket.socket(socket.AF_UNIX); s.connect(os.environ["XDG_RUNTIME_DIR"] + "/hypr/" + os.environ["HYPRLAND_INSTANCE_SIGNATURE"] + "/.socket2.sock")
for line in s.makefile(errors="replace"):
    if line.startswith("activewindowv2>>"): print("0x" + line.strip()[16:], flush=True)' > /tmp/focused & FOCUS=$!; sleep .3; }
    pick() { # LABEL X ADDRESS
        hover $KITTY $Y; is "$1: open" "$(preview)" true
        inject move $KITTY 750 move $2 660; sleep .2; watch_focus; inject click; sleep 1; kill $FOCUS
        is "$1: it has the focus and keeps it" "$(active) $(tail -1 /tmp/focused) $(preview)" "$3 $3 false"
        inject move 1275 300; sleep .4
    }
    hover $KITTY $Y; sleep .2; part preview-other-space "340,520 600x280"; inject move 1275 300; sleep .4
    pick "a window above others" 530 "$here"
    hyprctl dispatch "hl.dsp.focus({ window = \"address:$(address work)\" })" > /dev/null; sleep .4
    pick "a window of another space" 742 "$shelf"
    is "and its space is the one on the screen" "$(hyprctl -j activeworkspace | jq .id)" 2
    hyprctl dispatch 'hl.dsp.focus({ workspace = 1 })' > /dev/null; sleep .5
    hyprctl dispatch "hl.dsp.window.move({ workspace = \"special:bubble\", follow = false, window = \"address:$shelf\" })" > /dev/null; sleep .6
    inject move $KITTY $Y; sleep .9; part preview-parked "340,520 600x280"; inject move 1275 300; sleep .4
    pick "a parked window" 742 "$shelf"
fi

if lane edges; then
    echo " Edges"
    window kitty "두 번째 터미널"; plain; put kitty 260 200 540 340; inject move 640 300
    prefs() { echo "{\"version\":1,\"edge\":\"$1\",\"autoHide\":$2,\"windowControlsCorner\":\"right\"}" > ~/.local/state/prefs.new; mv ~/.local/state/prefs.new ~/.local/state/quickshell-bar-prefs.json; }
    bar() { st '[.surfaces.bar.mapped, .surfaces.barSensor.mapped] | map(tostring) | join(" ")'; }
    edge() { # EDGE SURFACE ICON GAP CARD
        prefs $1 false; sleep .8; hover $3
        is "$1: open, as glass, along the whole side" "$(preview) $(glass barPreview) $(surface)" "true active $2"
        part preview-$1 "0,0 1280x800"
        inject move $4 sleep 250 move $5; sleep .4; is "$1: over the gap into a card" "$(preview)" true
        away "$1: closes"; sleep .3
    }
    edge top "0 48 1280 164" "$KITTY 28" "$KITTY 52" "540 130"
    edge left "48 0 222 800" "28 ${RAIL_Y:-399}" "52 ${RAIL_Y:-399}" "160 300"
    edge right "1010 0 222 800" "1252 ${RAIL_Y:-399}" "1228 ${RAIL_Y:-399}" "1120 300"

    prefs bottom true; sleep .5
    is "intellihide: bar stays visible while windows stay clear of it" "$(bar)" "true false"
    put kitty 260 200 540 570
    yes_ "auto-hide: the bar leaves once a window touches it" '[ "$(bar)" = "false true" ]' bar
    inject move 640 700 move 640 799 sleep 400 move $KITTY $Y; sleep .9; is "auto-hide: preview over a revealed bar" "$(bar) $(preview)" "true false true"
    inject move $KITTY 748 sleep 500 move 530 660; sleep 2.5; is "auto-hide: both stay under a pointer that rests in the preview" "$(bar) $(preview)" "true false true"
    hover $KITTY $Y; is "auto-hide: and back on the bar" "$(bar) $(preview)" "true false true"
    inject move $KITTY 748 move 530 660; sleep .3; inject move 640 300
    yes_ "auto-hide: both leave with it" '[ "$(bar) $(preview)" = "false true false" ]' bar; rest "auto-hide: hidden" 3
    put kitty 260 200 540 340
    yes_ "intellihide: bar comes back when the window moves clear" '[ "$(bar)" = "true false" ]' bar
    prefs bottom false; yes_ "always there again" '[ "$(bar)" = "true false" ]' bar; sleep .4

    hover $KITTY $Y
    hyprctl eval 'hl.monitor({ output = "", mode = "1600x1000@60", position = "0x0", scale = 1 })' > /dev/null; sleep 1
    is "another resolution closes it" "$(preview)" false
    inject move 640 300; sleep .4; hover $KITTY $Y; is "and it opens on that" "$(preview) $(surface)" "true 0 788 1600 164"
    hyprctl eval 'hl.monitor({ output = "", mode = "1920x1200@60", position = "0x0", scale = 1.5 })' > /dev/null; sleep 1
    inject move 640 300; sleep .5; hover $KITTY $Y; is "open again" "$(preview)" true
    screen=$(hyprctl -j monitors | jq -r '.[0].name'); hyprctl output create headless > /dev/null; sleep .5; hyprctl output remove "$screen" > /dev/null; sleep 1.2
    is "its screen is gone, and so is it" "$(preview)" false
    yes_ "the bar is on the other one" '[ "$(st .surfaces.bar.mapped)" = true ]'
fi
is "no plate, no error, nothing refused" "$(glassed plates) $(glassed gl_errors) $(glassed rejected) $(glassed fill_failures)" "0 0 0 0"
inject move 640 300; sleep .5; rest "at the end" 3
clean
