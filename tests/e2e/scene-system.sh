echo "Sound, brightness, media, theme, toasts and the tray"
python3 -I /tmp/menus-e2e/fake_services.py player 2> $O/player.log &
shell; window work "작업 창" light; put work 160 90 760 460
echo " OSD"
do_ volumeUp; yes_ "volumeUp: 45 %" '[ "$(cat /tmp/fake/volume | cut -c1-4)" = 0.45 ]'; is "the shell knows" "$(st .volume)" 45
sleep .3; is "the OSD is up" "$(st .surfaces.osd.mapped)" true; shot osd-volume; do_ volumeDown; do_ volumeDown; yes_ "twice down: 35 %" '[ "$(st .volume)" = 35 ]'
do_ volumeMute; yes_ "muted" '[ "$(st .muted)" = true ] && [ "$(cat /tmp/fake/muted)" = 1 ]'; sleep .2; shot osd-muted; do_ volumeMute
do_ brightnessUp; do_ brightnessUp; yes_ "brightness 70 to 80 %" '[ "$(st .brightness)" = 80 ]'; sleep .2; shot osd-brightness; do_ brightnessDown; yes_ "and 75 %" '[ "$(st .brightness)" = 75 ]'
sleep 2; is "the OSD leaves" "$(st .surfaces.osd.mapped)" false
echo " Media"
status_of() { dbus-send --session --print-reply --dest=org.mpris.MediaPlayer2.music /org/mpris/MediaPlayer2 org.freedesktop.DBus.Properties.GetAll string:org.mpris.MediaPlayer2.Player | grep -oE 'Playing|Paused|밤편지|Midnight City' | tr '\n' ' '; }
do_ mediaToggle; yes_ "mediaToggle" '[[ "$(status_of)" == *Paused* ]]' status_of; do_ mediaToggle; do_ mediaNext; yes_ "mediaNext" '[[ "$(status_of)" == *Midnight* ]]' status_of; do_ mediaPrev
echo " Control center"
is "it owns both names" "$(st '[.notificationServer, .trayWatcher] | map(tostring) | join(" ")')" "true true"
do_ toggleControlCenter; sleep .7; shot control-light; is "glass by the compositor" "$(glass controlCenter)" active
read -r x y <<< "$(sed -n 's/^brightness //p' /tmp/e2e/places)"; before=$(st .brightness)
/tmp/bin/uiui-inject move $((x + 1)) $y move $x $y press left sleep 250 move $((x - 30)) $y sleep 60 move $((x - 60)) $y sleep 700 release left & sleep .9; shot slider-drag; wait $!; sleep .4
after=$(st .brightness); expect "dragging the lens dims the screen ($before to $after %)" $(( after < before && $(cat /sys/class/backlight/fake/brightness) == after * 4 ))
notify-send -a 메시지 "회의가 10분 뒤에 시작해요" "3층 회의실에서 만나요"; sleep .7; is "a toast beside the control center" "$(st '[.toasts, .surfaces.notifications.mapped, .open[0]] | map(tostring) | join(" ")')" "1 true controlCenter"; shot toast-beside
tile=$(sed -n 's/^theme //p' /tmp/e2e/places); inject move $tile sleep 60 click; yes_ "the theme tile: dark" '[ "$(st .theme) $(cat ~/.local/state/system-theme)" = "dark dark" ]'; sleep .9; shot control-dark
inject click; yes_ "and light" '[ "$(st .theme) $(cat ~/.local/state/system-theme)" = "light light" ]'
do_ toggleControlCenter; sleep .5; shot toast-alone; sleep 4.5; is "toasts expire" "$(st '[.toasts, .surfaces.notifications.mapped] | map(tostring) | join(" ")')" "0 false"
theme dark; is "a theme from outside" "$(st .theme)" dark; do_ reloadTheme
echo " Tray"
: > $O/tray.log; tray dropbox Dropbox; yes_ "a real tray icon registers" '[ "$(st .trayItems)" = 1 ]'; sleep .6; shot tray
at=$(sed -n 's/^tray //p' /tmp/e2e/places); inject move $at click; yes_ "a click activates it" 'grep -q "^Activate" $O/tray.log'
do_ toggleControlCenter; sleep .4; inject move $at press right sleep 40 release right; yes_ "its menu opens" '[ "$(st .surfaces.barMenu.mapped)" = true ] && grep -q "Event 0 opened" $O/tray.log'
is "and takes the place of the popup" "$(open_)" ""; sleep .4; shot tray-menu
do_ toggleStartMenu; yes_ "a popup takes the menu's" '[ "$(open_) $(st .surfaces.barMenu.mapped)" = "startMenu false" ]'; do_ toggleStartMenu
clean
