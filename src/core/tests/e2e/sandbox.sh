#!/usr/bin/env bash
# sandbox.sh BUILD OUTDIR SCENE.sh   runs one scene inside a private headless Hyprland with LumenGlass.
#
# Nothing reaches the live session: /run, /tmp, /home and the pid, ipc and network namespaces are private, and
# only the GPU's render node is exposed. wpctl, pactl and brightnessctl are scripts.
set -euo pipefail
here=$(dirname "$(realpath "$0")"); build=$(realpath "$1"); out=$(realpath -m "$2"); scene=$3
root=$(realpath "$here/../../../.."); uiui=${UIUI_LINUX:-$HOME/Projects/uiui-linux}
glass=${LUMEN_GLASS:-$HOME/.local/lib/lumen-glass.so} config=${LUMEN_CONFIG:-$HOME/.config/hypr/config/lumenglass.lua}
mkdir -p "$out"
inner='
mkdir -p "$XDG_RUNTIME_DIR" ~/.local/state ~/.config/hypr/config ~/.config/gtk-3.0 ~/.local/lib
cp /tmp/e2e/hyprland.lua ~/.config/hypr/; cp /tmp/lumenglass.lua ~/.config/hypr/config/; cp /tmp/lumen-glass.so ~/.local/lib/
printf "[Settings]\ngtk-icon-theme-name=Papirus-Dark\n" > ~/.config/gtk-3.0/settings.ini
echo light > ~/.local/state/system-theme
LD_PRELOAD=/tmp/uiui/headless_gpu.so Hyprland > /tmp/out/hyprland.log 2>&1 & export HPID=$!
for _ in $(seq 100); do sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-*" -type s | head -1); [ -n "$sock" ] && break; sleep 0.1; done
[ -n "$sock" ] || { echo "Hyprland did not start"; tail -30 /tmp/out/hyprland.log; exit 1; }
export WAYLAND_DISPLAY=$(basename "$sock") HYPRLAND_INSTANCE_SIGNATURE=$(ls "$XDG_RUNTIME_DIR/hypr" | head -1)
for _ in $(seq 20); do hyprctl monitors | grep -q Monitor && break; hyprctl output create headless >/dev/null; sleep .3; done; sleep .7
hyprctl dismissnotify >/dev/null
. /tmp/e2e/lib.sh; . "/tmp/e2e/$1"; finish
'
exec timeout "${LIMIT:-60}" bwrap --ro-bind / / --dev /dev --dev-bind /dev/dri/renderD128 /dev/dri/renderD128 --proc /proc \
  --tmpfs /run --tmpfs /tmp --tmpfs /home --dir /home/test --bind "$out" /tmp/out \
  --ro-bind "$here" /tmp/e2e --ro-bind "$build" /tmp/bin --ro-bind "$uiui/.build-linux/Platform/Linux/tests" /tmp/uiui \
  --ro-bind "$root/services/build/tests/test_window" /tmp/test_window \
  --ro-bind "$glass" /tmp/lumen-glass.so --ro-bind "$config" /tmp/lumenglass.lua \
  --unshare-pid --unshare-ipc --unshare-net --die-with-parent --new-session --clearenv \
  --setenv PATH /usr/bin --setenv HOME /home/test --setenv USER test --setenv LANG C.UTF-8 \
  --perms 0700 --dir /run/user/test --setenv XDG_RUNTIME_DIR /run/user/test \
  --setenv HYPRLAND_NO_SD_VARS 1 --setenv HYPRLAND_NO_SD_NOTIFY 1 \
  --chdir /home/test dbus-run-session -- bash -c "$inner" bash "$scene"
