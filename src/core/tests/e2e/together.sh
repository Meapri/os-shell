echo "everything in view"
shell; say "poll 0"; say "osd-hold 0"
ctl volumeUp > /dev/null; sleep .6; shot wallpaper-osd-light; theme dark; shot wallpaper-osd-dark; theme light
for app in "firefox Firefox 3366cc" "org.kde.dolphin Documents f4f4f8" "kitty Terminal 1e1e2e"; do window $app; ctl parkActiveToBubble > /dev/null; sleep .3; done
window org.kde.kate "notes.md" f7f7fa; ctl toggleActiveFloat > /dev/null; sleep .5
is "wallpaper, OSD, bubbles and controls are up" "$(field wallpaper shown)$(field osd shown)$(field bubbles shown)$(field controls shown)" 1111
rest "wallpaper, OSD, bubbles and controls" 5
IFS=, read -r x y w h <<< "$(active)"; right=$((x + w))
say "poll 1"; s=$(switches); sleep 4; echo "        default polling of a floating window: $(( $(switches) - s )) context switches in 4 s"
ctl toggleActiveFloat > /dev/null; sleep .5; rest "default settings, a tile in focus" 4
ctl toggleActiveFloat > /dev/null; say "poll 0" .5
AFTER=.6 inject move $((right - 41)) $((y + 5)); AFTER=.9 inject move $((right - 57)) $((y + 20)); AFTER=.6 inject move $((right - 180)) $((y + 76))
shot bubbles-corner-controls; theme dark; shot bubbles-corner-controls-dark; theme light
AFTER=1.2 inject move 640 760; ctl setSnapPreview left > /dev/null; sleep .5; shot snap-preview-left
rest "with the snap preview too"
theme dark; shot snap-preview-left-dark; theme light
ctl setSnapPreview none > /dev/null; say "osd-hold 1.6"; ctl volumeUp > /dev/null; sleep 2.2; is "the OSD leaves again" "$(field osd mapped)" 0
