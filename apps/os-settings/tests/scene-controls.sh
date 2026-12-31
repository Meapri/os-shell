. /tmp/tests/helpers.sh; echo "os-settings: display, networks, devices and sound by mouse"
state=~/.local/state
settings
press "위치/좌측"; yes_ "bar position" '[ "$(cat $state/quickshell-bar-edge)" = left ] && grep -q "\"edge\":\"left\"" $state/quickshell-bar-prefs.json'
press "자동 숨김"; yes_ "bar auto-hide" 'grep -q "\"autoHide\":false" $state/quickshell-bar-prefs.json'
press section/windows 1; press "창 버튼 위치/왼쪽 위"; yes_ "window buttons" 'grep -q "\"windowControlsCorner\":\"left\"" $state/quickshell-bar-prefs.json && grep -q "\"windowControlsCorner\":\"left\"" $state/os-shell-prefs.json'
yes_ "and those of GTK programs" 'grep -qx "gtk-decoration-layout=close,minimize,maximize:" ~/.config/gtk-3.0/settings.ini && grep -qx "gtk-decoration-layout=close,minimize,maximize:" ~/.config/gtk-4.0/settings.ini'
called "gsettings set org.gnome.desktop.wm.preferences button-layout close,minimize,maximize:" "and of those that are running"; shot buttons-left
press "창 버튼 위치/오른쪽 위"; called "gsettings set org.gnome.desktop.wm.preferences button-layout :minimize,maximize,close" "back to the right"
yes_ "in the files too" 'grep -qx "gtk-decoration-layout=:minimize,maximize,close" ~/.config/gtk-3.0/settings.ini && grep -qx "gtk-decoration-layout=:minimize,maximize,close" ~/.config/gtk-4.0/settings.ini'; shot buttons-right
press section/appearance 1; a=$(where "화면 밝기/0%"); b=$(where "화면 밝기/100%"); y=${a#* }; a=${a% *}; b=${b% *}; m=$(( a + (b - a) * 7 / 10 )); d=$(( (b - a) * 215 / 1000 )) # the way of the drag, a part of the track
inject move $((m - 3)) $y move $m $y press left sleep 150 move $((m - d / 2)) $y move $((m - d)) $y sleep 300 release left & sleep .5; shot slider-dragged; wait $!; sleep .7
yes_ "brightness follows the slider" 'grep -q "^brightnessctl -m -c backlight set" /tmp/fake/calls && (( $(cat /sys/class/backlight/fake/brightness) < 260 && $(cat /sys/class/backlight/fake/brightness) > 120 ))'
printf '{"version":1,"edge":"top","autoHide":true,"windowControlsCorner":"right"}' > $state/quickshell-bar-prefs.json; sleep .5; away; shot prefs-from-outside
press "테마/다크" 1; sleep .8; called "system-theme dark"; says "dark=1" "the window is dark"; away; sleep .3; shot dark-after-click
hyprctl eval 'hl.config({ general = { layout = "dwindle" } })' > /dev/null; echo light > $state/system-theme; sleep .6; says "dark=0" "follows the theme when something else changes it"
press "테마/다크" 1; sleep 1.2; yes_ "the layout outlives the reload of a theme switch" '[[ $(option general:layout) == *dwindle* ]]'
press section/network 1; sleep .8
press "주변 네트워크"; sleep .6; called "nmcli rescan" "searches for networks"
press "사무실 회의실"; sleep 1.2; called "nmcli --wait 25 dev wifi connect 사무실 회의실" "connects to a saved network"; away; shot wifi-connected
press "이웃집 공유기"; uncalled "connect 이웃집" "never tries a network whose password it lacks"; shot wifi-password
press "Wi-Fi"; sleep .5; called "nmcli radio wifi off"; away; shot radios-off
press "Wi-Fi"; sleep .5; called "nmcli radio wifi on"
press section/bluetooth 1; sleep .5
press "Pulsar Mouse"; called "bluetoothctl connect AA:BB:CC:00:00:02"
press "버즈 프로"; called "bluetoothctl disconnect AA:BB:CC:00:00:01"
press "블루투스"; called "bluetoothctl power off"; away; shot bluetooth
press section/sound 1; sleep .6
press "출력 음량/100%"; sleep .4; yes_ "volume follows the slider" 'grep -q "^wpctl set-volume @DEFAULT_AUDIO_SINK@ 1.0000" /tmp/fake/calls'
press "음소거"; called "wpctl set-mute @DEFAULT_AUDIO_SINK@ 1"
press "마이크 음소거"; called "wpctl set-mute @DEFAULT_AUDIO_SOURCE@ 1"; away; shot muted
echo 0 > /tmp/fake/sink.mute; echo 0.25 > /tmp/fake/sink.volume; echo "Event 'change' on sink #1" >> /tmp/fake/events; sleep .7; shot volume-from-outside
rest probe "idle after all this" 2
quit; never probe "failed|rror" "without errors"
yes_ "everything on the screen could be drawn" '! grep -q "no Vulkan implementation" $O/probe.log'
