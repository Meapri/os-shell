#!/usr/bin/env bash
# sandbox.sh OUTDIR [SCENE...]   runs scenes of this directory inside a private headless Hyprland.
#
# Nothing reaches the live session: /run, /tmp, /home and the pid, ipc and network namespaces are private, both
# buses are the sandbox's own, and only the GPU's render node is exposed. The commands behind the system
# controls (wpctl, nmcli, systemctl, ...) are stand-ins from fake-bin.sh that write down what they are asked.
set -euo pipefail
here=$(dirname "$(realpath "$0")"); build=${BUILD:-$here/../../build}; out=$(realpath -m "$1"); shift
uiui=${UIUI:-$HOME/Projects/uiui-linux}
glass=${LUMEN_GLASS:-$HOME/.local/lib/lumen-glass.so} config=${LUMEN_CONFIG:-$HOME/.config/hypr/config/lumenglass.lua}
ime=${HANUL_IME:-$HOME/.local/bin/hanul-ime} papers=${WALLPAPERS:-$here}
measure() { sed -n "s/.*constexpr int $1 = \([0-9]*\);.*/\1/p" "$here/../../../bar/include/os_shell/bar/bar_model.hpp"; }
depth=$(($(measure kBarHeight) + $(measure kEdgeMargin))) end=$(measure kEndMargin) # what the panels stand beside
[ $# -gt 0 ] || set -- open typing start start-few start-task start-rest start-contrast control control-rest control-lists control-edges session control-contrast toasts contrast caret
mkdir -p "$out"
inner='
mkdir -p "$XDG_RUNTIME_DIR" ~/.local/state ~/.local/bin ~/.config/hypr/config ~/.config/gtk-3.0 ~/.local/lib /tmp/fake
cp /tmp/uiui-e2e/hyprland.lua ~/.config/hypr/; cp /tmp/lumenglass.lua ~/.config/hypr/config/; cp /tmp/lumen-glass.so ~/.local/lib/
echo light > ~/.local/state/system-theme
[ -f /tmp/gtk-settings.ini ] && cp /tmp/gtk-settings.ini ~/.config/gtk-3.0/settings.ini
. /tmp/e2e/fake-bin.sh
LD_PRELOAD=/tmp/bin/headless_gpu.so Hyprland > /tmp/out/hyprland.log 2>&1 & export HPID=$!
for _ in $(seq 100); do sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-*" -type s | head -1); [ -n "$sock" ] && break; sleep 0.1; done
[ -n "$sock" ] || { echo "Hyprland did not start"; tail -30 /tmp/out/hyprland.log; exit 1; }
export WAYLAND_DISPLAY=$(basename "$sock") HYPRLAND_INSTANCE_SIGNATURE=$(ls "$XDG_RUNTIME_DIR/hypr" | head -1)
for _ in $(seq 20); do hyprctl monitors | grep -q Monitor && break; hyprctl output create headless >/dev/null; sleep .3; done; sleep .7
hyprctl dismissnotify >/dev/null
. /tmp/uiui-e2e/lib.sh; . "/tmp/e2e/$1"; finish
'
pass=(); for name in ${PASS:-}; do pass+=(--setenv "$name" "${!name}"); done # variables a build of the plugin reads
code=0
for scene in "$@"; do
  echo "== $scene"
  gtk=(); [ -f "$HOME/.config/gtk-3.0/settings.ini" ] && gtk=(--ro-bind "$HOME/.config/gtk-3.0/settings.ini" /tmp/gtk-settings.ini)
  timeout "${LIMIT:-150}" bwrap --ro-bind / / --dev /dev --dev-bind /dev/dri/renderD128 /dev/dri/renderD128 --proc /proc \
    --tmpfs /run --tmpfs /tmp --tmpfs /home --dir /home/test --bind "$out" /tmp/out \
    --ro-bind "$here" /tmp/e2e --ro-bind "$uiui/Platform/Linux/tests/e2e" /tmp/uiui-e2e \
    --ro-bind "$uiui/.build-linux/Platform/Linux/tests" /tmp/bin --ro-bind "$build" /tmp/menus --ro-bind "$papers" /tmp/papers \
    --ro-bind "$HOME/Projects/os-shell/services/build/tests/test_window" /tmp/test_window \
    --ro-bind "$glass" /tmp/lumen-glass.so --ro-bind "$config" /tmp/lumenglass.lua --ro-bind "$ime" /tmp/hanul-ime "${gtk[@]}" \
    --unshare-pid --unshare-ipc --unshare-net --die-with-parent --new-session --clearenv \
    --setenv PATH /tmp/fake:/usr/bin --setenv HOME /home/test --setenv USER "${DEMO_USER:-$USER}" --setenv LANG ko_KR.UTF-8 \
    --perms 0700 --dir /run/user/test --setenv XDG_RUNTIME_DIR /run/user/test \
    --setenv HYPRLAND_NO_SD_VARS 1 --setenv HYPRLAND_NO_SD_NOTIFY 1 --setenv OS_SHELL_MENUS_SANDBOX 1 --setenv BAR_DEPTH "$depth" --setenv BAR_END "$end" "${pass[@]}" \
    --chdir /home/test dbus-run-session --config-file=/tmp/e2e/bus.conf -- bash -c "$inner" bash "$scene.sh" || code=1
done
exit $code
