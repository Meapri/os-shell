# The same titlebar in other places: very narrow, beyond the screen, tiled, on a second screen of another scale.
. /tmp/e2e/edges.sh
damage() { # [SECONDS]   how often something is damaged from now on. What is in the log already comes first
    local seen; timeout $(( ${1:-1} + 1 )) stdbuf -oL hyprctl rollinglog -f > /tmp/rolling & sleep .5; seen=$(grep -ac 'Damage: Box' /tmp/rolling)
    sleep ${1:-1}; echo $(( $(grep -ac 'Damage: Box' /tmp/rolling) - seen ))
}
term one; put one 200 200 600 300; front one
# A cursor between two whole points: both halves of each edge belong to the button
for x in 758.2 794.4; do away; a=$(pixel 766 181); inject move 776 176 move $x 181; is "hover at $x" "$(differs $a $(pixel 766 181))" yes; done
hyprctl dispatch "hl.dsp.window.move({ x = 200.5, y = 200.7, window = \"address:$(address one)\" })" > /dev/null; away

# narrow: the bar stays whole and has the buttons there is room for
put one 400 200 100 300; away; shot narrow; is "narrow: a bar" "$(( $(pixel 420 166) > 240 ))$(( $(pixel 450 166) > 240 ))" 11
inject move 412 181 click; sleep .5; is "narrow: no button that is not there" "$(space one)" 1
inject move 439 181 click; sleep .6; is "narrow: maximize" "$(state one | cut -d' ' -f5)" 1; btn one $MAX $MIDDLE; put one 200 200 600 300

# Nothing is drawn for a window that is not on the screen
echo 'hl.config({ debug = { disable_logs = false, log_damage = true } })' >> ~/.config/hypr/hyprland.lua; hyprctl reload > /dev/null; sleep .8 # the log only listens to a reload
away; sleep .6; inject sleep 700 move 300 600 move 400 620 move 900 640 move 1000 300 & is "the cursor elsewhere: no damage" "$(damage)" 0; wait $!
inject sleep 700 move 739 181 move 300 600 & expect "on a button: damage" "$(damage)"; wait $!; is "at rest: none" "$(damage 2)" 0
term busy sh -c 'i=0; while :; do i=$((i+1)); printf "\033]2;title %d\007" $i; sleep .05; done'; put busy 300 400 500 200; sleep .3
expect "a title that changes: damage" $(( $(damage) > 5 )); to_space busy 7; sleep .8
is "on another workspace: none" "$(damage)" 0
hyprctl dispatch "hl.dsp.window.kill({window=\"address:$(address busy)\"})" > /dev/null

# tiled in the scrolling layout
front one; hyprctl dispatch 'hl.dsp.window.float({ action = "toggle" })' > /dev/null; sleep .8; read -r x y w h <<< "$(box one)"
is "tiled: room for the bar" "$(( y >= 38 ))$(titlebars one)" 11; away; a=$(pixel $((x + w - 34)) $((y - 19))); inject move $((x + w - 25)) $((y - 19)) move $((x + w - 24)) $((y - 19))
is "tiled: hover" "$(differs $a $(pixel $((x + w - 34)) $((y - 19))))" yes; shot tiled
b=$(state one); btn one $MAX $MIDDLE; is "tiled: maximize" "$(state one | cut -d' ' -f5)" 1; btn one $MAX $MIDDLE; is "tiled: and back" "$(state one)" "$b"
hyprctl dispatch 'hl.dsp.window.float({ action = "toggle" })' > /dev/null; sleep .6

# a second screen, at 1x
lua 'hl.monitor({ output = "SECOND", mode = "1280x800@60", position = "1280x0", scale = 1 })'; hyprctl output create headless SECOND > /dev/null; sleep 1.5
put one 1500 200 600 300; away; sleep .5; hyprctl -j monitors | jq -c '.[]|[.name,.x,.scale]' | xargs > $O/monitors.txt
is "second screen: it is there" "$(box one)" "1500 200 600 300"
a=$(pixel 2066 181); hyprctl dispatch 'hl.dsp.cursor.move({ x = 2076, y = 181 })' > /dev/null; sleep .3; is "second screen: hover" "$(differs $a $(pixel 2066 181))" yes; shot second
put one 980 200 600 300; sleep .6; is "moved away from the cursor: no hover" "$(pixel 1546 185)" "$(pixel 1509 185)"; shot across; hyprctl output remove SECOND > /dev/null; sleep 1; is "the second screen goes" "$(alive)$(titlebars one)" yes1
