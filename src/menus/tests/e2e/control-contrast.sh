echo "Every ink of the control center, 4.5:1 and more on the hardest backdrops"
. /tmp/e2e/common.sh; . /tmp/e2e/contrast-lib.sh
say d "toasts off"
for look in dark light; do
    hardest $look
    for i in 1 2 3; do notify-send -t 60000 -a "앱 $i" "알림 $i" "본문 $i"; done
    say d "open control"; up control; shot contrast-control-$look 0
    enough "$look: the battery and its time" $P $((CONTROL_X + 220)) $((CONTROL_Y + 41))
    enough "a round button" $P $(by 12 9 $(at settings))
    enough "a line and its state" $S $(by 60 0 $(at wifi))
    enough "power profiles" $P $(by 35 0 $(at profile))
    enough "the chosen one" $P $(by 35 0 $(at profile 1))
    enough "the player" $S $((CONTROL_X + 200)) $((CONTROL_Y + 444))
    /tmp/bin/uiui-inject move $(at bluetooth) sleep 40 move $(by 3 2 $(at bluetooth)) sleep 1200 &
    hover=$!; sleep .6; enough "a line under the pointer" $S $(by 60 0 $(at bluetooth)); wait $hover
    inject move $(at wifi) click move 300 300; sleep .8; shot contrast-control-page-$look 0
    enough "a page's name" $P $((CONTROL_X + 200)) $((CONTROL_Y + 41))
    enough "a network and its state" $S $(by 60 0 $(at item 1))
    inject move $(at back) click; sleep .6
    inject move $(at inbox) click move 300 300; sleep .8; shot contrast-control-notes-$look 0
    enough "a notification" $S $(by 60 0 $(at note))
    enough "clear all" $P $(by -40 0 $(at notes-clear))
    inject move $(at notes-clear) click; sleep .3
    say d state; saw d 'history=0' "the measured page was the inbox"
    say d "close control" .5; kill $page; sleep .4
done
bye
