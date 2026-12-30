echo "snap preview"
shell; say "poll 0"
is "hidden" "$(field snap shown)$(field snap mapped)" 00
window firefox "Mozilla Firefox" f4f4f8; window kitty "~/Projects" 25304a; sleep .3
ctl toggleActiveFloat > /dev/null; sleep .4; hyprctl dispatch 'hl.dsp.window.move({ x = 380, y = 130, window = "activewindow" })' > /dev/null
is "setSnapPreview left" "$(ctl setSnapPreview left)" ok; sleep .6
is "shown" "$(field snap shown)" 1; echo "        glass: $(stats | grep ^snap)"
shot snap-left-light; rest "a preview in view"
before=$(field snap presents); ctl setSnapPreview left > /dev/null; sleep .3; is "the same zone again draws nothing" "$(field snap presents)" "$before"
for zone in right top-right bottom-left maximize center bubble; do ctl setSnapPreview $zone > /dev/null; sleep .4; shot snap-$zone; done
theme dark; ctl setSnapPreview left > /dev/null; sleep .4; shot snap-left-dark
say "reserve 0 0 0 50"; ctl setSnapPreview top-left > /dev/null; sleep .4; shot snap-reserved; say "reserve 0 0 0 0"
ctl setSnapPreview none > /dev/null; sleep .15; is "none hides it at once" "$(field snap shown)$(field snap mapped)$(field snap images)" 000
is "nothing left in the plugin" "$(glassed active_surfaces)" 0
rest "after the preview"
echo "the preview is where the window lands"
theme light 0; ctl toggleActiveFloat > /dev/null 2>&1; ctl toggleActiveFloat > /dev/null 2>&1
for zone in left right top-left top-right bottom-left bottom-right center maximize; do
    say "snap $zone" .4; is "$zone" "$(active)" "$(sed -n 's/^preview at=//p' $O/shell.log | tail -1)"
done
say "reserve 0 0 0 50" .4
for zone in left top-right center; do say "snap $zone" .4; is "$zone above a bar" "$(active)" "$(sed -n 's/^preview at=//p' $O/shell.log | tail -1)"; done
