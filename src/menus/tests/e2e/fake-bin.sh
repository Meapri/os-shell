# Sourced by the sandbox before the compositor starts: stand-ins for the machine. Every command appends itself
# to /tmp/fake/calls.
export DEMO_SYSFS=/tmp/fake/sys; F=/tmp/fake
mkdir -p $F/sys/backlight/intel $F/sys/power_supply/{BAT0,AC}
echo 400 > $F/sys/backlight/intel/max_brightness; echo 280 | tee $F/sys/backlight/intel/{brightness,actual_brightness} > /dev/null
( cd $F/sys/power_supply; echo Battery > BAT0/type; echo 82 > BAT0/capacity; echo Discharging > BAT0/status
  echo 11600000 > BAT0/voltage_now; echo 48000000 > BAT0/energy_now; echo 59000000 > BAT0/energy_full; echo 9400000 > BAT0/power_now
  echo Mains > AC/type; echo 0 > AC/online )
echo 0.62 > $F/volume; echo 0 > $F/muted; echo enabled > $F/wifi; : > $F/calls
make() { cat > "$1"; sed -i "1i #!/bin/bash\necho \"$(basename "$1") \$*\" >> $F/calls" "$1"; chmod +x "$1"; }
make $F/wpctl <<'S'
cd /tmp/fake
case $1 in
  get-volume) [[ $2 == *SOURCE* ]] && echo "Volume: 0.50" || echo "Volume: $(cat volume)$([ "$(cat muted)" = 1 ] && echo " [MUTED]")" ;;
  set-volume) echo "$3" > volume ;;
  set-mute) echo "$3" > muted ;;
esac
S
echo alsa.speaker > $F/sink
make $F/pactl <<'S'
case "$*" in
  subscribe) exec sleep infinity ;;
  get-default-sink) cat /tmp/fake/sink ;;
  set-default-sink*) echo "$2" > /tmp/fake/sink ;;
  *"list sinks") cat <<J
[{"name":"alsa.speaker","description":"HD Audio Speaker","properties":{"node.nick":"Speaker","device.icon_name":"audio-speakers"}},
 {"name":"bluez.buds","description":"Galaxy Buds","properties":{"device.icon_name":"audio-headset"}},
 {"name":"alsa.hdmi","description":"HD Audio HDMI","properties":{"node.nick":"HDMI 1","device.icon_name":"video-display"}}]
J
  ;;
esac
S
make $F/brightnessctl <<'S'
p=${*: -1}; echo $((${p%\%} * 4)) | tee /tmp/fake/sys/backlight/intel/{brightness,actual_brightness} > /dev/null
S
make $F/nmcli <<'S'
cd /tmp/fake
case "$*" in
  "radio wifi") cat wifi ;;
  "radio wifi on") echo enabled > wifi ;;
  "radio wifi off") echo disabled > wifi ;;
  *list*) printf '%s\n' yes:78:WPA2:Hanul_5G no:64:WPA2:Hanul_2.4G no:52:WPA3:Studio no:40::Cafe no:31:WPA2:iptime ;;
  *connect*Cafe) ;;
  *connect*) echo "Error: Secrets were required, but not provided." >&2; exit 4 ;;
esac
S
make ~/.local/bin/system-theme <<< 'echo "$1" > ~/.local/state/system-theme'
for name in systemctl uwsm hyprlock wl-copy bluetoothctl powerprofilesctl; do make $F/$name <<< 'exit 0'; done
# The system bus: a second private one with BlueZ and the power profiles on it
export DBUS_SYSTEM_BUS_ADDRESS=$(dbus-daemon --config-file=/tmp/e2e/bus.conf --fork --print-address)
/usr/bin/python3 - <<'P'
import struct, zlib
n = 256
rows = b"".join(b"\0" + b"".join(bytes((255 - 180 * y // n, 120 - 60 * y // n + 50 * x // n, 60 + 170 * y // n)) for x in range(n)) for y in range(n))
part = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
open("/tmp/fake/cover.png", "wb").write(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 2, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b""))
P
/usr/bin/python3 /tmp/e2e/fake_services.py system 2> /tmp/out/fake-system.log &
/usr/bin/python3 /tmp/e2e/fake_services.py player 2> /tmp/out/fake-player.log &
# What the launch history knows
cat > ~/.local/state/quickshell-launcher-history.json <<H
{"version":1,"apps":{"firefox":{"n":14,"t":$(($(date +%s) * 1000 - 420000))},"kitty":{"n":22,"t":$(($(date +%s) * 1000 - 5400000))},"org.kde.dolphin":{"n":6,"t":$(($(date +%s) * 1000 - 90000000))},"org.gnome.Calculator":{"n":2,"t":$(($(date +%s) * 1000 - 200000000))}}}
H
