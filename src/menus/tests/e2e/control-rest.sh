echo "Control center: player, buttons and rest"
. /tmp/e2e/common.sh
. /tmp/e2e/control-places.sh
s() { say d state .3; }
say d "open control" .8
echo " Player"
inject move $(control_at play) click; sleep .3; s; saw d "playing=0" "pause"; inject move $(control_at next) click; sleep .3; s; saw d "Midnight City" "next track"
echo " At rest"
/tmp/bin/uiui-inject move $(control_at wifi) sleep 5500 move 640 300 & sleep 1; control_still "the pointer resting on a tile" 3; wait $!; sleep .6; control_still "settled control center" 3
inject type '<Esc>'; hidden control; control_still "everything hidden" 2
say d "open control" .8; inject move $(control_at session) click; saw d "action togglePanel" "power button"; hidden control; say d "close session" .5
say d "open control" .8; inject move $(control_at settings) click; saw d "action openSettings" "settings button"; hidden control
bye
