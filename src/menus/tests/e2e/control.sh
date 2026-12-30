echo "Control center and session menu"
. /tmp/e2e/common.sh
say d "open control"; shown control
s() { say d state .3; }
# Two clicks 1.6 s apart without moving, looked at in between. A pointer is gone with the process that made it.
twice() { mark d; /tmp/bin/uiui-inject "$@" click sleep 1600 click & sleep .7; }
s; saw d "volume=0.62 muted=0 brightness=0.70 wifi=1 ssid=\[Hanul_5G\] bluetooth=1 dnd=0 light=1 profile=balanced battery=82" "the machine's state is read"
echo " Sliders"
# One pointer for the whole drag: it is gone with the process that made it
inject move 1112 606 press left $(for x in $(seq 1100 -10 1000); do echo move $x 606; done) sleep 900 release left & sleep .7; shot slider-lens 0; cards 2 "both cards keep their glass while the slider is held"; wait $!; sleep .4; s
saw d "brightness=0\.1" "dragging the brightness slider"; calls "brightnessctl.*%" "reaches brightnessctl"
inject move 1096 646 press left $(for x in $(seq 1100 10 1180); do echo move $x 646; done) release left; sleep .5; s
saw d "volume=0\.[89]" "dragging the volume slider"; calls "wpctl set-volume" "reaches wpctl"
twice move 904 646; sleep .5; s; saw d "muted=1" "the speaker mutes"; wait $!; sleep .5; s; saw d "muted=0" "and unmutes"
echo " Tiles"
twice move 1198 450; s; saw d "dnd=1" "do not disturb"; wait $!; sleep .5; s; saw d "dnd=0" "and off"
twice move 950 450; sleep .5; s; saw d "wifi=0" "Wi-Fi off"; calls "nmcli radio wifi off" "through nmcli"; wait $!; sleep .5; s; saw d "wifi=1" "and on"
twice move 950 537; sleep .7; s; saw d "light=0" "dark theme"; shot control-switched .3; wait $!; sleep .5; s; saw d "light=1" "light theme"
echo " Player"
inject move 1195 702 click; sleep .3; s; saw d "playing=0" "pause"; inject move 1230 702 click; sleep .3; s; saw d "Midnight City" "next track"
/tmp/bin/uiui-inject move 1074 537 sleep 6500 move 640 300 & sleep 1; shot control-hover .1; still control "the pointer resting on a tile" 3; wait $!; sleep 1; still control "settled control center" 4
inject type '<Esc>'; hidden control
still control "everything hidden" 3
say d "open control" .8; inject move 1243 768 click; saw d "action togglePanel" "power button"; hidden control; say d "close session" .6
echo " Session menu"
say d "open session"; shown session; inject move 640 600; sleep .8; still session "settled session menu" 4
inject type '<Esc>'; hidden session
say d "open session" .7; inject move 448 394 click; sleep .8; calls "hyprlock|lock-session" "lock"; hidden session
say d "open session" .7; twice move 832 394; grep -q poweroff /tmp/fake/calls && bad "one click does not power off" "" || ok "one click does not power off"
shot session-confirm 0; wait $!; sleep .8; calls "systemctl.*poweroff" "the second one does"; hidden session
bye
