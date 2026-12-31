# Minimize, maximize, close, drag: a window with our titlebar (kitty) and ones with their own (editor, settings).
. /tmp/e2e/windows.sh; shell; kitty > $O/kitty.log 2>&1 & opened kitty
B="154 90 972 602 0 1" FULL="0 38 1280 706"
s() { state kitty; }; bar() { btn kitty $1 $MIDDLE; }
is "opens inside its rule's box, bar included" "$(s)" "$B"
bar $MAX; is "maximize fills the work area" "$(s)" "$FULL 1 1"; bar $MAX; is "and back" "$(s)" "$B"
dbl 500 71; is "double click maximizes" "$(s)" "$FULL 1 1"; dbl 500 19; is "and back again" "$(s)" "$B"
bar $MIN; is "minimize" "$(space kitty)" special:bubble; icon 3 5; is "the bottom bar brings it back" "$(s)" "$B"
bar $MAX; bar $MIN; is "minimize while maximized" "$(space kitty)" special:bubble; icon 3 5; is "comes back maximized" "$(s)" "$FULL 1 1"; bar $MAX
inject move 400 71 press left move 410 80 move 430 100 move 450 120 sleep 50 move 460 130 release left; sleep .6; is "drag keeps the size" "$(s | cut -d' ' -f3-)" "972 602 0 1"
inject move 460 130 press left move 470 120 move 500 60 move 560 10 sleep 60 move 600 3 sleep 120 release left; sleep .9; is "drag to the top maximizes" "$(s)" "$FULL 0 1"
bar $MAX; is "its size is back" "$(s | cut -d' ' -f3-)" "972 602 0 1"
hyprctl dispatch 'hl.dsp.window.fullscreen({mode="fullscreen"})' > /dev/null; sleep .8; is "fullscreen has no bar" "$(s | cut -d' ' -f1-5)" "0 0 1280 800 2"; shot fullscreen
hyprctl dispatch 'hl.dsp.window.fullscreen({mode="fullscreen"})' > /dev/null; sleep .8
bar $CLOSE; yes_ "close" '[ -z "$(address kitty)" ]'

gnome-text-editor > $O/editor.log 2>&1 & ctl toggleSettings > /dev/null; opened $EDITOR_ os-settings
is "apps with a titlebar of their own keep just that" "$(titlebars $EDITOR_)$(titlebars os-settings)" 00
while read -r class min max close middle n total; do
    front $class; b=$(state $class); btn $class $min $middle; is "$class: minimize" "$(space $class)" special:bubble; icon $n $total; is "$class: the bottom bar brings it back" "$(state $class)" "$b"
    btn $class $max $middle; is "$class: maximize" "$(state $class | cut -d' ' -f5)" 1; btn $class $max $middle; is "$class: and back" "$(state $class)" "$b"
    btn $class $max $middle; b=$(state $class); btn $class $min $middle; icon $n $total; is "$class: comes back maximized" "$(state $class)" "$b"
    [ $class = os-settings ] && shot own; btn $class $close $middle; yes_ "$class: close" "[ -z \"\$(address $class)\" ]"
done <<< "os-settings 104 68 32 38 6 6
$EDITOR_ 97 60 23 23 4 5"
is "the compositor lives" "$(alive)" yes
