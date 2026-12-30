# Sourced by the sandbox before the compositor starts: stand-ins for the programs that would change the machine.
# Each writes down how it was called, in /tmp/fake/calls.
F=/tmp/fake; mkdir -p $F/bin
echo 0.40 > $F/volume; echo 0 > $F/muted; echo enabled > $F/wifi; : > $F/calls; : > $F/events
make() { cat > "$1"; sed -i "1i #!/bin/bash\necho \"$(basename "$1") \$*\" >> $F/calls" "$1"; chmod +x "$1"; }
make $F/bin/wpctl <<'S'
cd /tmp/fake
case $1 in
  get-volume) [[ $2 == *SOURCE* ]] && echo "Volume: 0.50" || echo "Volume: $(cat volume)$([ "$(cat muted)" = 1 ] && echo " [MUTED]")" ;;
  set-volume) echo "$3" > volume; echo 0 > muted; echo "Event 'change' on sink #1" >> events ;;
  set-mute) echo "$3" > muted; echo "Event 'change' on sink #1" >> events ;;
esac
S
make $F/bin/pactl <<< 'exec tail -n0 -f /tmp/fake/events'
make $F/bin/brightnessctl <<'S'
p=${*: -1}; echo $((${p%\%} * 4)) | tee /sys/class/backlight/fake/{brightness,actual_brightness} > /dev/null
S
make $F/bin/nmcli <<'S'
cd /tmp/fake
case "$*" in
  "radio wifi") cat wifi ;;
  "radio wifi on") echo enabled > wifi ;;
  "radio wifi off") echo disabled > wifi ;;
  *list*) echo "yes:78:WPA2:Hanul_5G"; echo "no:40:WPA2:Cafe" ;;
esac
S
make ~/.local/bin/system-theme <<'S'
echo "$1" > ~/.local/state/system-theme; hyprctl eval 'require("config.lumenglass").sync()' > /dev/null
S
# `uwsm app -- PROGRAM`: only looks at what would start
for name in systemctl uwsm hyprlock wl-copy wl-paste bluetoothctl powerprofilesctl gsettings; do make $F/bin/$name <<< 'exit 0'; done
