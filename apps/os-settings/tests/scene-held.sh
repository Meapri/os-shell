. /tmp/tests/helpers.sh; echo "os-settings: rows come and go under a held button"
# Presses $1 and lets go of it after a while; $2 happens in between
hold() {
    local at= i b; for i in $(seq 20); do b=$(where "$1"); [ -n "$b" ] && [ "$b" = "$at" ] && break; at=$b; sleep .1; done
    inject move $(( ${at% *} - 1 )) ${at#* } move $at press left sleep 700 release left & local h=$!
    sleep .35; eval "$2"; wait $h
}
codecs() { printf "$1" > /tmp/fake/codecs; echo "Event 'change' on card #60" >> /tmp/fake/events; }
one='a2dp-sink|151|Playback (codec LDAC)'; two="$one\na2dp-sink-aac|148|Playback (codec AAC)"
settings --section bluetooth
for i in 1 2 3; do
    codecs "$one"; sleep .6; : > /tmp/fake/calls
    hold "버즈 프로" 'codecs "$two"'; called "bluetoothctl disconnect AA:BB:CC:00:00:01" "a card appears below ($i)"
    yes_ "and is there afterwards" '[ -n "$(where 코덱/AAC)" ]'
    codecs "$one"; sleep .6; : > /tmp/fake/calls
    hold "Pulsar Mouse" 'codecs "$two"'; called "bluetoothctl connect AA:BB:CC:00:00:02" "a card appears above ($i)"
    sleep .3; : > /tmp/fake/calls
    hold "버즈 프로" 'codecs "$one"'; called "bluetoothctl disconnect AA:BB:CC:00:00:01" "a card goes ($i)"
    yes_ "and is gone afterwards" '[ -z "$(where 코덱/AAC)" ]'
done; away; shot held-bluetooth
# The list arrives .4 s after it is asked for
press section/network 1; sleep .8; : > /tmp/fake/calls
printf '82|WPA2|집_5G\n70|WPA2|새 네트워크\n64|WPA2|사무실 회의실' > /tmp/fake/networks
at=$(where "사무실 회의실"); b=$(where "주변 네트워크")
inject move $b click sleep 60 move $at press left sleep 900 release left
called "nmcli --wait 25 dev wifi connect 사무실 회의실" "a network appears above"; yes_ "and is there afterwards" '[ -n "$(where "새 네트워크")" ]'
away; shot held-network
rest probe "idle after all this" 2
quit; never probe "failed|rror" "without errors"
