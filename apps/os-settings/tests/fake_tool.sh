#!/bin/bash
# Stands in for every program that would change the machine; its name decides which. Calls are logged.
S=/tmp/fake; name=${0##*/}
get() { cat "$S/$1" 2>/dev/null || echo "$2"; }
set_() { echo "$2" > "$S/$1.new"; mv "$S/$1.new" "$S/$1"; }
case "$name $*" in "wpctl get-volume"* | "pactl subscribe" | "pactl -f json list cards" | "nmcli -t"* | "nmcli -g"* | "nmcli radio wifi" | "systemctl --user"*) ;; "hyprctl "*) [ "$1" != repl ] || echo "$name $*" >> $S/calls ;; *) echo "$name $*" >> $S/calls ;; esac
case $name in
    wpctl)
        kind=sink; [[ "$*" == *SOURCE* ]] && kind=source
        case $1 in
            get-volume) echo "Volume: $(get $kind.volume 0.62)$([ "$(get $kind.mute 0)" = 1 ] && echo ' [MUTED]')" ;;
            set-volume) set_ $kind.volume "$3"; echo "Event 'change' on $kind #1" >> $S/events ;;
            set-mute) set_ $kind.mute "$3"; echo "Event 'change' on $kind #1" >> $S/events ;;
        esac ;;
    pactl)
        case "$*" in
            subscribe) exec tail -n0 -f $S/events ;;
            *"list cards")
                # Named the way PipeWire 1.6 does: the best profile of each kind has no codec in its name
                on=$(get codec a2dp-sink); rows=
                while IFS='|' read -r profile priority description; do
                    rows+="${rows:+,}\"$profile\":{\"description\":\"$description\",\"sinks\":1,\"sources\":0,\"priority\":$priority,\"available\":true}"
                done <<< "$(get codecs $'off|0|Off\nbap-duplex|535|High Fidelity Duplex (BAP Source/Sink, codec LC3)\na2dp-sink|151|High Fidelity Playback (A2DP Sink, codec LDAC)\na2dp-sink-aac|148|High Fidelity Playback (A2DP Sink, codec AAC)\na2dp-sink-sbc_xq|146|High Fidelity Playback (A2DP Sink, codec SBC-XQ)\na2dp-sink-sbc|147|High Fidelity Playback (A2DP Sink, codec SBC)\nheadset-head-unit|5|Headset Head Unit (HSP/HFP, codec LC3-SWB)\nheadset-head-unit-cvsd|2|Headset Head Unit (HSP/HFP, codec CVSD)')"
                echo "[{\"name\":\"alsa_card.pci\",\"properties\":{},\"profiles\":{},\"active_profile\":\"HiFi\"},{\"name\":\"bluez_card.AA_BB_CC_00_00_01\",\"properties\":{\"api.bluez5.address\":\"AA:BB:CC:00:00:01\"},\"profiles\":{$rows},\"active_profile\":\"$on\"}]" ;;
            # The headset takes a moment, and refuses AAC
            set-card-profile*) { sleep .6; [ "$3" = a2dp-sink-aac ] || set_ codec "$3"; echo "Event 'change' on card #60" >> $S/events; } > /dev/null 2>&1 & ;;
        esac ;;
    nmcli)
        case "$*" in
            "radio wifi") get wifi enabled ;;
            "radio wifi on") set_ wifi enabled ;;
            "radio wifi off") set_ wifi disabled ;;
            *"wifi list"*)
                [ "$(get wifi enabled)" = enabled ] || exit 0
                [[ "$*" == *"--rescan yes" ]] && { echo "nmcli rescan" >> $S/calls; sleep .4; }
                on=$(get ssid 집_5G)
                while IFS='|' read -r signal security ssid; do
                    echo "$([ "$ssid" = "$on" ] && echo yes || echo no):$signal:$security:$ssid"
                done <<< "$(get networks $'82|WPA2|집_5G\n64|WPA2|사무실 회의실\n47|WPA3|이웃집 공유기\n31||Cafe Free WiFi')" ;;
            *"connection show") printf 'u1:802-11-wireless\nu2:802-11-wireless\nu3:loopback\n' ;;
            *"connection show u1") echo 집_5G ;;
            *"connection show u2") echo "사무실 회의실" ;;
            *"wifi connect"*) sleep .3; set_ ssid "${*: -1}"; ;;
        esac ;;
    brightnessctl) v=${*: -1}; echo $(( ${v%\%} * 4 )) > /sys/class/backlight/fake/brightness ;;
    systemctl)
        case "$*" in
            *" show "*) echo "ActiveState=$(get ime.active active)"; echo "UnitFileState=$(get ime.enabled enabled)" ;;
            "--user enable hanul-ime.service") echo "$name $*" >> $S/calls; set_ ime.enabled enabled ;;
            "--user disable hanul-ime.service") echo "$name $*" >> $S/calls; set_ ime.enabled disabled ;;
            *) echo "$name $*" >> $S/calls ;;
        esac ;;
    hyprctl) exec /usr/bin/hyprctl "$@" ;; # the real one; only what changes the glass is logged
    pkexec) exec "$@" ;;
    gsettings) echo "'Pretendard Medium 11'" ;;
    system-theme) sleep .2; set_ theme "$1"; echo "$1" > ~/.local/state/system-theme.new; mv ~/.local/state/system-theme.new ~/.local/state/system-theme; hyprctl reload > /dev/null ;;
esac
