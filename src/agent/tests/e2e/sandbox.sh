#!/usr/bin/env bash
# sandbox.sh BIN OUTDIR SCENE.sh   runs one scene of the agent panels inside a private headless Hyprland.
#
# BIN has os-shell-agent-harness. /run, /tmp, /home and the pid, ipc and network namespaces are private and
# only the GPU's render node is exposed, so nothing reaches the live session, its daemon or the network.
# The compositor, glass plugin, input method and os-agentd are the installed ones; the engine is scripted.
set -euo pipefail
here=$(dirname "$(realpath "$0")"); bin=$(realpath "$1"); out=$(realpath -m "$2"); scene=$3
uiui=${UIUI_LINUX_DIR:-$HOME/Projects/uiui-linux}
helpers=${UIUI_TEST_BIN:-$uiui/.build-linux/Platform/Linux/tests}
glass=${LUMEN_GLASS:-$HOME/.local/lib/lumen-glass.so} config=${LUMEN_CONFIG:-$HOME/.config/hypr/config/lumenglass.lua}
ime=${HANUL_IME:-$HOME/.local/bin/hanul-ime} agentd=${OS_AGENTD:-$HOME/.local/bin/os-agentd}
window=${TEST_WINDOW:-$HOME/.local/bin/uiui-kitgallery} wallpaper=${WALLPAPER:-/usr/share/hypr/wall2.png}
command -v bwrap grim kitty Hyprland > /dev/null || { echo "skipped: bwrap, grim, kitty or Hyprland is missing"; exit 77; }
for needed in "$helpers/uiui-inject" "$helpers/headless_gpu.so" "$glass" "$ime" "$agentd" "$window"; do
    [ -e "$needed" ] || { echo "skipped: $needed is missing"; exit 77; }
done
mkdir -p "$out"
inner='
mkdir -p ~/.local/state ~/.config/hypr/config ~/.config/os-agent ~/.local/lib
cp /tmp/uiui-e2e/hyprland.lua ~/.config/hypr/; cp /tmp/lumenglass.lua ~/.config/hypr/config/; cp /tmp/lumen-glass.so ~/.local/lib/
echo "{\"defaultEngine\":\"claude\",\"engines\":{\"claude\":{\"bin\":\"/tmp/e2e/fake_claude.sh\"},\"codex\":{\"bin\":\"/tmp/e2e/fake_claude.sh\"},\"agy\":{\"bin\":\"/tmp/e2e/fake_claude.sh\"}}}" > ~/.config/os-agent/config.json
echo light > ~/.local/state/system-theme
LD_PRELOAD=/tmp/bin/headless_gpu.so Hyprland > /tmp/out/hyprland.log 2>&1 & export HPID=$!
for _ in $(seq 100); do sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-*" -type s | head -1); [ -n "$sock" ] && break; sleep 0.1; done
[ -n "$sock" ] || { echo "Hyprland did not start"; tail -30 /tmp/out/hyprland.log; exit 1; }
export WAYLAND_DISPLAY=$(basename "$sock") HYPRLAND_INSTANCE_SIGNATURE=$(ls "$XDG_RUNTIME_DIR/hypr" | head -1)
for _ in $(seq 20); do hyprctl monitors | grep -q Monitor && break; hyprctl output create headless >/dev/null; sleep .3; done; sleep .7
hyprctl dismissnotify >/dev/null
hyprctl eval "hl.config({ misc = { enable_anr_dialog = false } })" >/dev/null
. /tmp/uiui-e2e/lib.sh; . /tmp/e2e/lib.sh; . "/tmp/e2e/$1"; finish
'
exec timeout "${LIMIT:-150}" bwrap --ro-bind / / --dev /dev --dev-bind /dev/dri/renderD128 /dev/dri/renderD128 --proc /proc \
  --tmpfs /run --tmpfs /tmp --tmpfs /home --dir /home/test --bind "$out" /tmp/out \
  --ro-bind "$here" /tmp/e2e --ro-bind "$uiui/Platform/Linux/tests/e2e" /tmp/uiui-e2e --ro-bind "$helpers" /tmp/bin \
  --ro-bind "$bin/os-shell-agent-harness" /tmp/os-shell-agent-harness --ro-bind "$agentd" /tmp/os-agentd \
  --ro-bind "$glass" /tmp/lumen-glass.so --ro-bind "$config" /tmp/lumenglass.lua --ro-bind "$ime" /tmp/hanul-ime \
  --ro-bind "$window" /tmp/test-window --ro-bind "$wallpaper" /tmp/wallpaper.png \
  --unshare-pid --unshare-ipc --unshare-net --die-with-parent --new-session --clearenv \
  --setenv PATH /usr/bin --setenv HOME /home/test --setenv USER test --setenv LANG C.UTF-8 --setenv TZ Asia/Seoul \
  --perms 0700 --dir /run/user/test --setenv XDG_RUNTIME_DIR /run/user/test \
  --setenv HYPRLAND_NO_SD_VARS 1 --setenv HYPRLAND_NO_SD_NOTIFY 1 --setenv FAKE_ENGINE_PACE "${FAKE_ENGINE_PACE:-.03}" --setenv LOOK "${LOOK:-dark}" \
  --chdir /home/test dbus-run-session -- bash -c "$inner" bash "$scene"
