echo "Control center: player, buttons and rest"
. /tmp/e2e/common.sh
s() { say d state .3; }
say d "open control" .8
echo " Player"
inject move $(at play) click; sleep .3; s; saw d "playing=0" "pause"; inject move $(at next) click; sleep .3; s; saw d "Midnight City" "next track"
echo " At rest"
# The player is still paused: while one plays its bar moves once a second
/tmp/bin/uiui-inject move $(at wifi) sleep 5500 move 640 300 & sleep 1; still control "the pointer resting on a tile" 3; wait $!; sleep .6; still control "settled control center" 3
inject type '<Esc>'; hidden control; still control "everything hidden" 2
say d "open control" .8; inject move $(at session) click; saw d "action togglePanel" "power button"; hidden control; say d "close session" .5
say d "open control" .8; inject move $(at settings) click; saw d "action openSettings" "settings button"; hidden control
bye
