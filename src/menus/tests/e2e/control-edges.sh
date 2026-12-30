echo "The control center beside a bar at the top, on its way in, without a player, and with more than fits"
. /tmp/e2e/common.sh
. /tmp/e2e/control-places.sh
say d "toasts off"
for i in $(seq 9); do notify-send -t 60000 -a "앱 $i" "알림 $i" "본문 $i" & sleep .06; done; sleep .3
say d "open control" 0; shot edge-entering .09; shot edge-player .8
pkill -f "fake_services.py player"; steady 1 "the player's row closes"; shot edge-no-player .3
# Without the player the inbox row stays anchored at the exact same distance from the bottom bar
inject move $(control_at inbox) click; steady 1 "to more than fits"; shot edge-many .3
inject move $((CONTROL_X + 150)) $((FLOOR - 200)) wheel 2; sleep .8; shot edge-scrolled 0; cards 1 "a list that scrolls leaves the glass alone"
# UiUi keeps the scroll indicator visible for a second before fading it.
sleep .7; control_still "scrolled" 2
say d "close control" .5
echo '{"version":1,"edge":"top","autoHide":true,"windowControlsCorner":"right"}' > ~/.local/state/prefs.new; mv ~/.local/state/prefs.new ~/.local/state/quickshell-bar-prefs.json; sleep .4
say d "open control" 0; steady 1 "from a bar at the top"; shot edge-top .3
inject move $(CONTROL_Y=$((BAR_DEPTH + 8 - 72)) control_at wifi) click; steady 1 "to a page"; shot edge-top-page .4
say d "close control" .5
bye
