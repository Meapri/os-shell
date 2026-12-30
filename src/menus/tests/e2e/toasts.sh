echo "Toasts and the inbox"
. /tmp/e2e/common.sh
/tmp/test_window right R 20242c & sleep .3; /tmp/test_window left L 2c2420 & sleep .4
note() { notify-send "$@" > $O/action.txt & sleep .5; }
window() { sleep .15; hyprctl activewindow | sed -n 's/.*class: //p'; }
has() { say d state; saw d "$1" "$2"; }
hidden toasts
note -t 60000 -a 하나 "첫 번째" "본문"; shown toasts; note -t 60000 -a 둘 "두 번째" "본문"; note -t 60000 -a 셋 -A default=열기 "세 번째" "본문"; has "toasts=3" "three toasts"; shot toasts .4
echo " Input region"
inject move 200 400; is "pointer over the left window" "$(window)" left
inject move 1090 50; is "a toast keeps the pointer" "$(window)" left
inject move 1090 95; is "the gap between two toasts lets it through" "$(window)" right
inject move 200 400; inject move 900 50; is "so does the space beside them" "$(window)" right
inject move 200 400; inject move 1090 360; is "and below" "$(window)" right
echo " Clicks"
inject move 1090 50 sleep 60 click; sleep .5; is "a click invokes the default action" "$(cat $O/action.txt)" default; has "toasts=2" "and takes the toast away"
/tmp/bin/uiui-inject move 1250 29 sleep 60 click sleep 1500 click & sleep .8; has "toasts=1 history=[12]" "x dismisses, the next toast moves up"
wait $!; hidden toasts; inject move 200 400; inject move 1090 50; is "nothing is left in the way" "$(window)" right
echo " Hover holds the clock"
note -t 1500 -a 넷 "네 번째" "본문"; mark d; /tmp/bin/uiui-inject move 1092 52 sleep 3000 move 200 600 & sleep 2.4; has "toasts=1" "a hovered toast stays"; wait $!; sleep 2.2; hidden toasts
echo " Inbox"
inject move 300 5; has "history=" "history"; echo "        $(recent d | grep -o 'history=[0-9]*')"
for i in 1 2 3 4; do notify-send -t 900 -a 앱$i "제목 $i" "본문 $i" & sleep .15; done; sleep 2; hidden toasts
say d "open control"; shown control; shot inbox .3; cards 2 "a long inbox leaves both cards their glass"
n=$(say d state; recent d | grep -o 'history=[0-9]*' | tail -1); inject move 1242 247 sleep 60 click; sleep .4; say d state; is "x removes a row" "$(recent d | grep -o 'history=[0-9]*' | tail -1)" "history=$((${n#history=} - 1))"
inject move 1050 260 wheel 3; shot inbox-scrolled .5
inject move 1222 205 sleep 60 click; sleep .6; has "history=0" "clear all"; shot inbox-empty .3
sleep .5; still control "settled" 3
inject type '<Esc>'; hidden control
say d "toasts off"; note -t 800 -a 앱 "숨김" "본문"; hidden toasts; say d "toasts on"
bye
