echo "corner controls"
shell; say "poll 0"
is "no window, no controls" "$(field controls shown)" 0
window firefox "Mozilla Firefox" f4f4f8; window kitty "~/Projects" dfe6f2
ctl toggleActiveFloat > /dev/null; sleep .5; echo "        floating at $(active)"
is "shown for the active window" "$(field controls shown)" 1
IFS=, read -r x y w h <<< "$(active)"; right=$((x + w))
crop corner-collapsed "$((right - 260)),$y 270x120"
rest "collapsed"
AFTER=.6 inject move $((right - 40)) $((y + 40)); is "the area below the strip belongs to the window" "$(field state expanded)" 0
AFTER=.6 inject move $((right - 41)) $((y + 5)); is "the strip opens the controls" "$(field state expanded)" 1
crop corner-expanded "$((right - 260)),$y 270x120"
rest "expanded"
AFTER=.9 inject move $((right - 56)) $((y + 20)); is "hovering the layout button opens the popover" "$(field state popover)" 1
crop corner-popover "$((right - 280)),$((y - 10)) 300x290"
rest "popover open"
AFTER=.9 inject move $((right - 180)) $((y + 80)); is "the pointer can travel into it" "$(field state popover)" 1; crop corner-popover-hover "$((right - 280)),$((y - 10)) 300x290"
AFTER=1.2 inject move 300 700; is "leaving closes both" "$(field state expanded)$(field state popover)" 00
AFTER=.6 inject move $((right - 42)) $((y + 5)); AFTER=.9 inject move $((right - 57)) $((y + 20)); AFTER=.6 inject move $((right - 181)) $((y + 70)) click
is "the first pane snaps to the left half" "$(active)" 0,0,640,800
is "and closes" "$(field state popover)" 0
AFTER=.6 inject move 300 700; crop corner-snapped "380,0 270x120"
AFTER=.6 inject move 600 5; AFTER=.6 inject move 584 20 click
crop corner-clicked "360,0 300x290"; echo "        after a click on the layout button: $(active), popover=$(field state popover)"
AFTER=1 inject move 300 700
IFS=, read -r x y w h <<< "$(active)"; right=$((x + w))
theme dark; AFTER=.6 inject move $((right - 41)) $((y + 5)); AFTER=.9 inject move $((right - 57)) $((y + 20)); is "the popover on a maximized window" "$(field state popover)" 1; crop corner-popover-dark "$((right - 280)),0 280x290"; theme light
AFTER=1 inject move 300 701; say "corner left" .6; crop corner-left "0,0 270x120"
AFTER=.7 inject move 40 5; is "the other corner" "$(field state expanded)" 1; crop corner-left-expanded "0,0 270x120"; AFTER=1 inject move 300 702; say "corner right" .6
hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = "fullscreen" })' > /dev/null; sleep .6; is "hidden in fullscreen" "$(field controls shown)" 0
hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = "fullscreen" })' > /dev/null; sleep .6; is "and back" "$(field controls shown)" 1
IFS=, read -r x y w h <<< "$(active)"; right=$((x + w)); n=$(count)
AFTER=.6 inject move $((right - 40)) $((y + 5)); AFTER=.6 inject move $((right - 90)) $((y + 20)) click
is "— parks it" "$(field bubbles shown)" 1; ctl popLastBubble > /dev/null; sleep .6
IFS=, read -r x y w h <<< "$(active)"; right=$((x + w))
AFTER=.6 inject move $((right - 40)) $((y + 5)); AFTER=.6 inject move $((right - 21)) $((y + 20)); crop corner-close "$((right - 260)),$y 270x120"; AFTER=.8 inject move $((right - 22)) $((y + 20)) click
is "× closes it" "$(count)" $((n - 1))
echo "commands on real windows"
for command in cycleWindowWidth toggleActiveFloat toggleShowDesktop toggleShowDesktop syncWindows toggleActiveFloat; do is "$command" "$(ctl $command 2>&1)" ok; sleep .3; done
