#!/usr/bin/env bash
# sandbox.sh PROGRAM OUTDIR SCENE.sh [BWRAP ARGS...]   os-lock-preview or os-lock in a private headless Hyprland
# at 1920x1200, 1.5x. In there it is /tmp/PROGRAM.
#
# Nothing reaches the live session or the machine: /run, /tmp, /home and the pid, ipc and network namespaces
# are private, only the GPU's render node is exposed, and the battery, LEDs, nmcli and player are fakes.
set -euo pipefail
here=$(dirname "$(realpath "$0")"); program=$(realpath "$1"); out=$(realpath -m "$2")
uiui=${OS_SHELL_UIUI_SRC:-$HOME/Projects/uiui-linux}
tools=${UIUI_TEST_TOOLS:-$uiui/.build-linux/Platform/Linux/tests}
mkdir -p "$out/sys/power_supply/BAT0" "$out/sys/leds/input0::capslock"
echo 0 > "$out/sys/leds/input0::capslock/brightness"
for pair in type=Battery present=1 capacity=78 status=Discharging; do echo "${pair#*=}" > "$out/sys/power_supply/BAT0/${pair%%=*}"; done
fonts=(); [ -d "$HOME/.config/fontconfig" ] && fonts=(--ro-bind "$HOME/.config/fontconfig" /home/test/.config/fontconfig)
inner='
mkdir -p ~/.local/state ~/.config/hypr /tmp/fake /tmp/fakebin; touch /tmp/fake/wifi
ln -s /tmp/tests/fake_nmcli.sh /tmp/fakebin/nmcli; export PATH=/tmp/fakebin:$PATH
cp /tmp/tests/hyprland.lua ~/.config/hypr/; echo dark > ~/.local/state/system-theme
LD_PRELOAD=/tmp/bin/headless_gpu.so Hyprland > /tmp/out/hyprland.log 2>&1 & export HPID=$!
for _ in $(seq 100); do sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-*" -type s | head -1); [ -n "$sock" ] && break; sleep 0.1; done
[ -n "$sock" ] || { echo "Hyprland did not start"; tail -30 /tmp/out/hyprland.log; exit 1; }
export WAYLAND_DISPLAY=$(basename "$sock") HYPRLAND_INSTANCE_SIGNATURE=$(ls "$XDG_RUNTIME_DIR/hypr" | head -1)
for _ in $(seq 20); do hyprctl monitors | grep -q Monitor && break; hyprctl output create headless >/dev/null; sleep .3; done; sleep .5
hyprctl dismissnotify >/dev/null
. /tmp/lib.sh; . /tmp/tests/helpers.sh; . "/tmp/tests/$1"; finish
'
exec timeout "${LIMIT:-100}" bwrap --ro-bind / / --dev /dev --dev-bind /dev/dri/renderD128 /dev/dri/renderD128 --proc /proc \
  --tmpfs /run --tmpfs /tmp --tmpfs /home --dir /home/test --dir /home/test/.config "${fonts[@]}" --bind "$out" /tmp/out \
  --bind "$out/sys/power_supply" /sys/class/power_supply --bind "$out/sys/leds" /sys/class/leds \
  --ro-bind "$here" /tmp/tests --ro-bind "$tools" /tmp/bin --ro-bind "$uiui/Platform/Linux/tests/e2e/lib.sh" /tmp/lib.sh \
  --ro-bind "$program" "/tmp/$(basename "$program")" "${@:4}" \
  --unshare-pid --unshare-ipc --unshare-net --die-with-parent --new-session --clearenv \
  --setenv PATH /usr/bin --setenv OS_SHELL_WALLPAPER "${OS_SHELL_WALLPAPER:-silk}" --setenv HOME /home/test --setenv USER test --setenv LANG C.UTF-8 --setenv TZ Asia/Seoul \
  --perms 0700 --dir /run/user/test --setenv XDG_RUNTIME_DIR /run/user/test \
  --setenv HYPRLAND_NO_SD_VARS 1 --setenv HYPRLAND_NO_SD_NOTIFY 1 \
  --chdir /home/test dbus-run-session -- bash -c "$inner" bash "$3"
