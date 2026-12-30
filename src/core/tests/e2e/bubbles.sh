echo "bubbles"
shell; say "poll 0"
is "no bubbles, no surface" "$(field bubbles shown)$(field bubbles mapped)" 00
echo "        GPU memory: $(field state gpu) KiB"
window firefox "Mozilla Firefox" 3366cc; window kitty "~/Projects" 1e1e2e; window org.kde.dolphin "Documents" f4f4f8
echo "        GPU memory with the corner controls: $(field state gpu) KiB"
is "park" "$(ctl parkActiveToBubble)" ok; sleep .4
is "the first bubble shows it" "$(field bubbles shown)" 1
echo "        GPU memory with bubbles: $(field state gpu) KiB"
ctl parkActiveToBubble > /dev/null; sleep .5
stats | grep -E "^(bubbles|slots)"
is "two slots" "$(stats | sed -n 's/^slots *//p' | wc -w)" 2
is "on compositor glass" "$(field bubbles glass)" active
crop bubbles "1130,240 150x320" 2
rest "bubbles in view"
AFTER=1.2 inject move 1246 376; is "the tooltip shows" "$(field tooltip shown)" 1; crop bubbles-tooltip "980,240 300x320" 2
AFTER=.6 inject move 600 500; is "and leaves" "$(field tooltip shown)" 0
rest "after hovering"
clients=$(count)
AFTER=.5 inject move 1246 377 click
is "a left click brings one back" "$(stats | sed -n 's/^slots *//p' | wc -w),$(count)" "1,$clients"
AFTER=.8 inject move 1246 401 press right release right
is "a right click closes the other" "$(count)" $((clients - 1))
is "empty: hidden at once" "$(field bubbles shown)$(field bubbles mapped)$(field bubbles images)" 000
is "popLastBubble has nothing left" "$(ctl popLastBubble 2>&1)" "error there is no bubble"
echo "a full strip"
for app in org.kde.kate org.kde.konsole firefox kitty mpv org.kde.dolphin; do window $app "$app" 445566; ctl parkActiveToBubble > /dev/null; done; sleep .5
is "seven or more windows stay in the strip" "$(field bubbles size)" 64x320
crop bubbles-full "1130,240 150x320" 2; theme dark; crop bubbles-full-dark "1130,240 150x320" 2
AFTER=.5 inject move 1246 524 click; crop bubbles-page2 "1130,240 150x320" 2
say "edge right" .5; crop bubbles-left "0,240 150x320" 2
is "popLastBubble" "$(ctl popLastBubble)" ok
