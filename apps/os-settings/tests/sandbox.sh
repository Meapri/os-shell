#!/usr/bin/env bash
# sandbox.sh BINARY OUTDIR SCENE.sh   os-settings in a private headless Hyprland at 1920x1200, 1.5x.
#
# Nothing reaches the live session or the machine: /run, /tmp, /home and the pid, ipc and network namespaces
# are private, only the GPU's render node is exposed, and fake_tool.sh and fake_system.py stand in for
# every program and service that could change something. os-agentd, os-ctl, os-bridge-mcp, hanul-ime and
# hanul-ctl are the installed ones, running in the sandbox.
set -euo pipefail
here=$(dirname "$(realpath "$0")"); binary=$(realpath "$1"); out=$(realpath -m "$2")
uiui=${OS_SHELL_UIUI_SRC:-$HOME/Projects/uiui-linux}
tools=${OS_SHELL_UIUI_BUILD:-$uiui/.build-linux}/Platform/Linux/tests
mkdir -p "$out/sys/backlight/fake" "$out/sys/power_supply/BAT0"
cd "$out/sys/backlight/fake"; echo 400 > max_brightness; echo 280 > brightness; echo 280 > actual_brightness
cd "$out/sys/power_supply/BAT0"
for pair in type=Battery present=1 capacity=78 status=Discharging cycle_count=123 voltage_now=11500000 power_now=8600000 \
    energy_now=46000000 energy_full=59000000 energy_full_design=63000000; do echo "${pair#*=}" > "${pair%%=*}"; done
cd "$out"
binds=(); for tool in os-agentd os-ctl os-bridge-mcp hanul-ime hanul-ctl; do
    [ -x "$HOME/.local/bin/$tool" ] && binds+=(--ro-bind "$HOME/.local/bin/$tool" "/tmp/installed/$tool"); done
# Lumen ID is called by its full path. Where it is installed, a stand-in without a camera lies over it.
lumen=/usr/local/bin/lumen-id; [ -e $lumen ] && binds+=(--ro-bind "$here/fake_lumen_id.py" $lumen)
# Optional extra coverage on machines with the matching compositor plugin.
if [ -n "${LUMEN_GLASS:-}" ]; then binds+=(--ro-bind "$LUMEN_GLASS" /tmp/lumen-glass.so); fi
inner='
mkdir -p "$XDG_RUNTIME_DIR" ~/.local/state ~/.local/bin ~/.config/hypr/config /tmp/fake /tmp/fakebin; touch /tmp/fake/{events,calls}
for t in wpctl pactl nmcli brightnessctl systemctl gsettings bluetoothctl powerprofilesctl hyprlock uwsm hyprctl; do ln -s /tmp/tests/fake_tool.sh /tmp/fakebin/$t; done
cmp -s /tmp/tests/fake_lumen_id.py /usr/local/bin/lumen-id && ln -s /tmp/tests/fake_tool.sh /tmp/fakebin/pkexec
ln -s /tmp/tests/fake_tool.sh ~/.local/bin/system-theme; ln -s /tmp/installed/* ~/.local/bin/
export PATH=/tmp/fakebin:$PATH
cp /tmp/tests/hyprland.lua ~/.config/hypr/; cp /tmp/inputs.lua ~/.config/hypr/config/; echo light > ~/.local/state/system-theme
export DBUS_SYSTEM_BUS_ADDRESS=$(dbus-daemon --session --fork --print-address)
python3 /tmp/tests/fake_system.py > /tmp/out/fake_system.log 2>&1 &
python3 ~/.local/bin/os-agentd > /tmp/out/agentd.log 2>&1 &
LD_PRELOAD=/tmp/bin/headless_gpu.so Hyprland > /tmp/out/hyprland.log 2>&1 & export HPID=$!
for _ in $(seq 100); do sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-*" -type s | head -1); [ -n "$sock" ] && break; sleep 0.1; done
[ -n "$sock" ] || { echo "Hyprland did not start"; tail -30 /tmp/out/hyprland.log; exit 1; }
export WAYLAND_DISPLAY=$(basename "$sock") HYPRLAND_INSTANCE_SIGNATURE=$(ls "$XDG_RUNTIME_DIR/hypr" | head -1)
for _ in $(seq 20); do hyprctl monitors | grep -q Monitor && break; hyprctl output create headless >/dev/null; sleep .3; done; sleep .7
hyprctl dismissnotify >/dev/null
if [ -e /tmp/lumen-glass.so ]; then
    hyprctl plugin load /tmp/lumen-glass.so || exit 1
    hyprctl eval "hl.plugin.lumen_glass.configure({enabled = true})" || exit 1
fi
~/.local/bin/hanul-ime > /tmp/out/ime.log 2>&1 &
sleep .5
. /tmp/lib.sh; . "/tmp/tests/$1"
if [ -e /tmp/lumen-glass.so ]; then
    for metric in gl_errors rejected plates fill_failures; do
        result=$(hyprctl repl "return hl.plugin.lumen_glass.stats().$metric" | tail -1 | tr -d "\"")
        if [ "$result" = 0 ]; then ok "lumen-glass $metric=0"; else bad "lumen-glass $metric" "$result"; fi
    done
fi
finish
'
exec timeout "${LIMIT:-150}" bwrap --ro-bind / / --dev /dev --dev-bind /dev/dri/renderD128 /dev/dri/renderD128 --proc /proc \
  --tmpfs /run --tmpfs /tmp --tmpfs /home --dir /home/test --bind "$out" /tmp/out \
  --bind "$out/sys/backlight" /sys/class/backlight --bind "$out/sys/power_supply" /sys/class/power_supply \
  --ro-bind "$here" /tmp/tests --ro-bind "$tools" /tmp/bin --ro-bind "$uiui/Platform/Linux/tests/e2e/lib.sh" /tmp/lib.sh \
  --ro-bind "$binary" /tmp/os-settings --ro-bind "$HOME/.config/hypr/config/inputs.lua" /tmp/inputs.lua "${binds[@]}" \
  --unshare-pid --unshare-ipc --unshare-net --die-with-parent --new-session --clearenv \
  --setenv PATH /usr/bin --setenv HOME /home/test --setenv USER test --setenv LANG C.UTF-8 --setenv TZ Asia/Seoul \
  --perms 0700 --dir /run/user/test --setenv XDG_RUNTIME_DIR /run/user/test \
  --setenv HYPRLAND_NO_SD_VARS 1 --setenv HYPRLAND_NO_SD_NOTIFY 1 \
  --chdir /home/test dbus-run-session -- bash -c "$inner" bash "$3"
