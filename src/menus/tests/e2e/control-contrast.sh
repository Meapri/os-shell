echo "Every ink of the control center, 4.5:1 and more on the hardest backdrops"
. /tmp/e2e/common.sh
. /tmp/e2e/control-places.sh
. /tmp/e2e/contrast-lib.sh
say d "toasts off"

# Bare points beside each run, in sheet coordinates. Each ink matches the
# view's adaptive sRGB value. The slider has a white lens on its filled rail.
probe() { enough "$1" "$2" "$((CONTROL_X + $3))" "$((CONTROL_Y + $4))"; }
for look in dark light; do
    hardest "$look"
    if [ "$look" = dark ]; then
        P=f8faff S=dce5fa C=d9e5ff T=ffffff L=f6f9ff
    else
        P=0f1524 S=2b3650 C=1b347f T=000000 L=ffffff
    fi
    for i in 1 2 3; do notify-send -t 60000 -a "앱 $i" "알림 $i" "본문 $i"; done
    say d "open control"; up control; shot contrast-control-$look 0
    probe "$look: page title" "$P" 125 30
    probe "Wi-Fi title" "$P" 107 241
    probe "active SSID" "$C" 208 241
    probe "Bluetooth title" "$P" 120 291
    probe "connected device" "$C" 190 291
    probe "notification title" "$P" 115 341
    probe "notification status" "$S" 187 341
    probe "brightness label" "$P" 88 404
    probe "brightness percentage" "$P" 108 404
    probe "volume label" "$P" 284 404
    probe "volume percentage" "$P" 305 404
    probe "the filled fader" "$L" 65 443
    probe "the volume fader" "$L" 253 443
    probe "the switch" ffffff 326 241
    probe "light theme" "$T" 35 486
    probe "dark theme" "$T" 117 486
    probe "output control" "$P" 345 486
    probe "the player" "$P" 149 166
    probe "its artist" "$S" 149 187
    probe "the inbox summary" "$S" 145 341
    probe "the battery" "$P" 107 86
    probe "the time that is left" "$S" 275 77
    probe "power mode" "$P" 221 77
    probe "selected power segment" "$T" 245 109
    probe "unselected power segment" "$T" 172 109
    /tmp/bin/uiui-inject move $(control_at bluetooth) sleep 40 move $(by 3 2 $(control_at bluetooth)) sleep 1200 &
    hover=$!; sleep .6; probe "hovered device" "$C" 193 291; wait "$hover"
    inject move $(control_at wifi) click move 300 300; sleep .8; shot contrast-control-page-$look 0
    probe "a page's name" "$P" 135 30
    probe "an active network" "$P" 194 81
    probe "active connection state" "$S" 194 102
    probe "a network" "$P" 194 193
    probe "its state" "$S" 194 214
    probe "signal percentage" "$S" 300 204
    inject move $(control_at back) click; sleep .6
    inject move $(control_at inbox) click move 300 300; sleep .8; shot contrast-control-notes-$look 0
    probe "a notification" "$P" 207 173
    probe "its app and time" "$S" 207 155
    probe "its text" "$S" 207 195
    probe "clear all" "$P" 228 28
    inject move $(control_at notes-clear) click; sleep .3
    say d state; saw d 'history=0' "the measured page was the inbox"
    say d "close control" .5; kill "$page"; sleep .4
done
bye
