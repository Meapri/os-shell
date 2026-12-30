echo "The control center's pages"
. /tmp/e2e/common.sh
. /tmp/e2e/control-places.sh
s() { say d state .3; }
say d "open control" .8
echo " Wi-Fi"
inject move $(control_at wifi) click; steady 1 "one card of glass on the way to the page"; shot page-wifi .3
calls "nmcli.*list.*--rescan yes" "it looks for networks"
control_still "with a page open" 3
inject move $(control_at item 3) click; sleep .5; calls "connect Cafe" "a network is chosen"
inject move $(control_at item 1) click; sleep .5; shot page-wifi-failed 0
inject move $(control_at page-switch) click; sleep .7; s; saw d "wifi=0" "its switch turns Wi-Fi off"; shot page-off 0; inject move $(by 1 0 $(control_at page-switch 0 1)) click; sleep .8; s; saw d "wifi=1" "and on, and the list is back"; shot page-on 0
echo " Back, and to the others"
inject move $(control_at back) click; steady 1 "one card on the way back"; shot page-back .3; stats control; saw d "shown=1" "which closes nothing"
inject move $(control_at bluetooth) click; sleep .5; shot page-bluetooth 0
inject move $(control_at item 1 2) click; sleep .4; calls "bluetoothctl connect 00:11:22:33:44:66" "a device connects"
inject move $(control_at page-switch 0 2) click; sleep .6; calls "bluetoothctl power off" "the page has the switch as well"
inject type '<Esc>'; sleep .5; inject move $(control_at output) click; sleep .5; shot page-output 0
inject move $(control_at item 1 3) click; sleep .5; calls "pactl set-default-sink" "an output is chosen"; shot page-output-chosen 0
echo " And out"
inject type '<Esc>'; sleep .6; stats control; saw d "shown=1" "Escape goes back first"; cards 1 "still one card"
inject type '<Esc>'; hidden control
say d "open control" .8; for i in 1 2 3; do inject move $(by $i 0 $(control_at wifi)) click type '<Esc>'; done; inject move $(control_at bluetooth) click; steady 1 "faster than the spring"
say d "close control"; hidden control; control_still "everything hidden" 2
say d "open control" .8; shot page-none 0; inject move $(control_at wifi) click; sleep .6; inject move $(control_at item 1) click; sleep .5; inject move $(by 1 0 $(control_at item 1)) click
saw d "action openSettings" "a network that wants its password leads to the settings"; hidden control
bye
