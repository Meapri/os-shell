echo "Toasts and the inbox"
. /tmp/e2e/common.sh
/tmp/test_window right R 20242c & sleep .3; /tmp/test_window left L 2c2420 & sleep .4
note() { notify-send "$@" > $O/action.txt & sleep .5; }
window() { sleep .15; hyprctl activewindow | sed -n 's/.*class: //p'; }
has() { say d state; saw d "$1" "$2"; }
hidden toasts
note -t 60000 -a 하나 "첫 번째" "본문"; shown toasts; note -t 60000 -a 둘 "두 번째" "본문"; note -t 60000 -a 셋 -A default=열기 "세 번째" "본문"; has "toasts=3" "three toasts"; shot toasts .4
cards 3 "each on a sheet of its own"; still toasts "three toasts at rest" 3
echo " Input region"
inject move 200 400; is "pointer over the left window" "$(window)" left
inject move $(at toast); is "a toast keeps the pointer" "$(window)" left
inject move 1110 71; is "the gap between two toasts lets it through" "$(window)" right
inject move 200 400; inject move 900 50; is "so does the space beside them" "$(window)" right
inject move 200 400; inject move 1090 390; is "and below" "$(window)" right
echo " Clicks"
inject move $(at toast) sleep 60 click; sleep .5; is "a click invokes the default action" "$(cat $O/action.txt)" default; has "toasts=2" "and takes the toast away"
/tmp/bin/uiui-inject move $(at toast-close) sleep 60 click sleep 1500 click & sleep .8; has "toasts=1 history=[12]" "x dismisses, the next toast moves up"
wait $!; hidden toasts; inject move 200 400; inject move $(at toast); is "nothing is left in the way" "$(window)" right
echo " More than there is room for"
for i in 1 2 3 4; do note -e -t 60000 -a 앱$i "제목 $i" "본문 $i"; done; has "toasts=4" "four toasts"; sleep .4; cards 3 "of which three are shown"; steady 3 "and stay"
n=$(notify-send -e -p -t 60000 -a 앱4 "제목 4" "본문 4"); sleep .3; notify-send -e -r $n -t 60000 -a 앱4 "바뀐 제목" "바뀐 본문"; sleep .2; steady 3 "one that is replaced keeps its sheet"
inject move $(at toast-close) sleep 80 click sleep 500 click sleep 500 click sleep 500 click; has "toasts=0" "x four times without moving"; hidden toasts
echo " Hover holds the clock"
note -t 1500 -a 넷 "네 번째" "본문"; mark d; /tmp/bin/uiui-inject move $(by 2 0 $(at toast)) sleep 3000 move 200 600 & sleep 2.4; has "toasts=1" "a hovered toast stays"; wait $!; sleep 2.2; hidden toasts
echo " Inbox"
inject move 300 5; has "history=" "history"; echo "        $(recent d | grep -o 'history=[0-9]*')"
for i in 1 2 3 4; do notify-send -t 900 -a 앱$i "제목 $i" "본문 $i" & sleep .15; done; sleep 2; hidden toasts
say d "open control"; shown control; shot inbox .3
n=$(say d state; recent d | grep -o 'history=[0-9]*' | tail -1); n=${n#history=}; inject move $(at inbox) click; sleep .7; shot inbox-page 0; cards 1 "the notifications are a page of the same card"
inject move $(at note-close) sleep 60 click; sleep .5; say d state; is "x removes a row" "$(recent d | grep -o 'history=[0-9]*' | tail -1)" "history=$((n - 1))"
inject move $(at notes-clear) sleep 60 click; sleep .6; has "history=0" "clear all"; shot inbox-empty .3
sleep .5; still control "settled" 3
inject type '<Esc>'; sleep .5
inject type '<Esc>'; hidden control
say d "toasts off"; note -t 800 -a 앱 "숨김" "본문"; hidden toasts; say d "toasts on"
bye
