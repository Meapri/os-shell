echo "Control center"
. /tmp/e2e/common.sh
s() { say d state .3; }
drag() { echo move $(at $1 $2) press left $(for v in $(seq $2 $(($3 > $2 ? 5 : -5)) $3); do echo move $(at $1 $v); done); }
say d "open control"; steady 1 "the card keeps its glass on the way in"; shown control
s; saw d "volume=0.62 muted=0 brightness=0.70 wifi=1 ssid=\[Hanul_5G\] bluetooth=1 dnd=0 light=1 profile=balanced battery=82" "the machine's state is read"
echo " Faders"
# One pointer for the whole drag: it is gone with the process that made it
inject $(drag brightness 70 5) sleep 900 release left & sleep .7; shot slider-held 0; steady 1 "the glass stays while the fader is held"; wait $!; sleep .4; s
saw d "brightness=0\.1" "dragging the brightness"; calls "brightnessctl.*%" "reaches brightnessctl"
inject move $(at volume 92) press left move $(by 1 0 $(at volume 92)) release left; sleep .5; s; saw d "volume=0\.9" "a press on the bare track"; calls "wpctl set-volume" "reaches wpctl"
# Not from where the last pointer was: the compositor would not tell the panel about it
inject $(drag volume 88 -45) release left; sleep .5; s; saw d "volume=0\.00" "a flick all the way down"; shot slider-ends 0
inject move $(at volume 92) press left move $(by 1 0 $(at volume 92)) release left; sleep .4; inject move $(at mute) click; sleep .5; s; saw d "volume=0\.[89]. muted=1" "the speaker mutes"; shot slider-muted 0
inject move $(by 1 0 $(at mute)) click; sleep .5; s; saw d "muted=0" "and unmutes"
echo " Switches"
inject move $(at inbox-switch) click; sleep .3; s; saw d "dnd=1" "notifications off"; shot switched .3; inject move $(by 1 0 $(at inbox-switch)) click; sleep .3; s; saw d "dnd=0" "and on"
inject move $(at wifi-switch) click; sleep .5; s; saw d "wifi=0" "Wi-Fi off"; calls "nmcli radio wifi off" "through nmcli"; inject move $(by 1 0 $(at wifi-switch)) click; sleep .5; s; saw d "wifi=1" "and on"
cards 1 "a switch leads nowhere"; stats control; saw d "shown=1" "and closes nothing"
inject move $(at profile 2) click; sleep .4; s; saw d "profile=performance" "a power profile at one press"; calls "powerprofilesctl set performance" "through powerprofilesctl"
inject move $(at profile 0) click; sleep .4; s; saw d "profile=power-saver" "and another"
inject move $(at profile 1) click; sleep .4; s; saw d "profile=balanced" "and the one in the middle"
inject move $(at theme) click; sleep .6; s; saw d "light=0" "dark"; inject move $(by 1 0 $(at theme)) click; sleep .6; s; saw d "light=1" "and light, at the same place"
bye
