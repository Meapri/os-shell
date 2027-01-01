# A press belongs to whoever got it: what a button, a titlebar and the app below it do with presses that end elsewhere.
. /tmp/e2e/edges.sh
term one; put one 200 200 600 300; front one # bar: y 162 to 200; close at 776, maximize at 739, minimize at 702
b=$(state one)
inject move 776 181 press left move 770 190 move 700 300 release left; sleep .5; is "close, released outside" "$(state one)" "$b"
inject move 776 181 press left move 760 181 move 739 181 release left; sleep .5; is "close, released on maximize" "$(state one)" "$b"
inject move 776 181 press left move 700 300 move 776 181 release left; yes_ "close, back on it" '[ -z "$(address one)" ]'
term two; put two 200 200 600 300; front two; b=$(state two)
inject move 600 300 press left move 700 220 move 776 181 release left; sleep .5; is "pressed in the app, released on close" "$(state two)" "$b"
is "the app gets its release" "$(presses two)" "left down left up"
n=$(heard two); inject move 600 300 press right move 700 220 move 500 181 release right; sleep .3; is "and that of the right button" "$(presses two $n)" "right down right up"
n=$(heard two); inject move 500 181 click sleep 600 press right release right; sleep .3; is "nothing of a click on the titlebar" "$(presses two $n)" ""
inject move 900 300 press left move 800 190 move 776 181 release left; sleep .5; is "pressed on the desktop, released on close" "$(state two)" "$b"

# The release is lost: the window is gone from under the cursor. It must not count for a later one.
inject move 776 181 press left sleep 900 release left & sleep .5; to_space two 7; wait $!; sleep .3
hyprctl dispatch "hl.dsp.window.move({ workspace = 1, window = \"address:$(address two)\" })" > /dev/null; sleep .6; front two; b=$(state two)
is "it is back" "$(state two | cut -d' ' -f1-4,6)" "200 200 600 300 1"
inject move 600 300 press left move 700 220 move 776 181 release left; sleep .5; is "a lost release is not made up for" "$(state two)" "$b"

# hover, with two titlebars at the same place
[ -n "$(address two)" ] || { term two; put two 200 200 600 300; }
term three; put three 190 208 610 292; away
for w in two three two; do # the bar that is above has the cursor, whichever it is
    front $w; away; a=$(pixel 766 185); inject move 774 181 move 776 181; c=$(pixel 766 185); is "hover: $w above" "$(differs $a $c)" yes
done
away; is "and it goes out again" "$(pixel 766 185)" "$a"
inject move 776 181 click; sleep .5; is "close takes one of the two" "$(hyprctl -j clients | jq -r '.[].class' | xargs)" three
inject move 776 190 click click; yes_ "two fast clicks on close" '[ -z "$(address three)" ]'; is "the compositor lives" "$(alive)" yes

# a menu of the app is open
env -u QT_WAYLAND_DISABLED_INTERFACES -u QT_WAYLAND_DECORATION WAYLAND_DEBUG=1 dolphin > $O/dolphin.log 2>&1 & D=org.kde.dolphin; opened $D; put $D 200 200 700 400; front $D
inject move 600 500 press right release right; sleep .8; is "its menu is open" "$(grep -c 'xdg_popup.*\.grab(' $O/dolphin.log)" 1; shot menu
inject move 400 181 click; sleep .6; is "the titlebar closes it" "$(grep -c 'popup_done' $O/dolphin.log)" 1

# The screen is locked with a finger on the titlebar: nothing moves below the lock screen, nor after it
term locked_; put locked_ 200 200 600 300; front locked_; b=$(state locked_)
inject move 400 181 press left sleep 1500 move 420 260 move 500 400 release left move 520 420 & M=$!; sleep .4
~/.local/bin/os-lock --mock-password secret > $O/lock.log 2>&1 & L=$!; yes_ "locked" 'hyprctl locked -j | grep -q true'; wait $M; sleep .5
for _ in $(seq 8); do kill -0 $L 2> /dev/null || break; inject type 'secret<Enter>'; sleep 1; done; until_ '! hyprctl locked -j | grep -q true' || kill $L; sleep .5; is "the window is where it was" "$(state locked_)" "$b"
inject move 776 181 click; yes_ "and its close works" '[ -z "$(address locked_)" ]'
