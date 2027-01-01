#!/usr/bin/env bash
# sandbox.sh OUTDIR SCENE.sh   one scene of the installed shell in a private headless Hyprland, 1920x1200 at 1.5x.
#
# Nothing reaches the live session or the machine: /run, /tmp, /home and the pid, ipc and network namespaces are
# private, both buses are the sandbox's own, and only the GPU's render node is exposed. The compositor runs a copy
# of the user's configuration after cutover.py. The shell, its command, the settings, the glass plugin, the input
# method and the agent daemon are the installed ones; the engine and what would change the machine are scripts.
set -euo pipefail
here=$(dirname "$(realpath "$0")"); root=$(realpath "$here/../.."); out=$(realpath -m "$1"); scene=$2
uiui=${UIUI_LINUX:-$HOME/Projects/uiui-linux}; local_=$HOME/.local
helpers=${UIUI_TEST_BIN:-$uiui/.build-linux/Platform/Linux/tests}
shell=${OS_SHELL:-$local_/bin/os-shell} ctl=${OS_SHELL_CTL:-$local_/bin/os-shell-ctl}
mkdir -p "$out/sys/backlight/fake" "$out/sys/power_supply/BAT0" "$out/sys/power_supply/AC"
( cd "$out/sys/backlight/fake"; echo 400 > max_brightness; echo 280 | tee brightness > actual_brightness
  cd "$out/sys/power_supply/BAT0"; for pair in type=Battery present=1 capacity=78 status=Discharging voltage_now=11500000 \
    power_now=8600000 energy_now=46000000 energy_full=59000000 energy_full_design=63000000; do echo "${pair#*=}" > "${pair%%=*}"; done
  cd ../AC; echo Mains > type; echo 0 > online )
settings=${OS_SETTINGS:-$local_/bin/os-settings} plugin=${LUMEN_GLASS:-$local_/lib/lumen-glass.so}
binds=(); [ -x "$settings" ] && binds+=(--ro-bind "$settings" "$local_/bin/os-settings")
for tool in os-agentd os-ctl os-bridge-mcp hanul-ime hanul-ctl; do
    [ -x "$local_/bin/$tool" ] && binds+=(--ro-bind "$local_/bin/$tool" "$local_/bin/$tool"); done
lock=${OS_LOCK:-$local_/bin/os-lock}; [ -x "$lock" ] && binds+=(--ro-bind "$lock" "$local_/bin/os-lock")
[ -n "${VK_LAYERS:-}" ] && binds+=(--ro-bind "$VK_LAYERS" /tmp/layers --setenv VK_LAYER_PATH /tmp/layers)
buttons=${WINDOW_BUTTONS:-$local_/lib/window-buttons.so}; [ -r "$buttons" ] && binds+=(--ro-bind "$buttons" "$local_/lib/window-buttons.so")
xwayland=false; ! grep -q '^# xwayland$' "$here/$scene" || xwayland=true
[ -f "${OS_SHELL_WALLPAPER:-}" ] && binds+=(--ro-bind "$(realpath "$OS_SHELL_WALLPAPER")" /tmp/wallpaper) && OS_SHELL_WALLPAPER=/tmp/wallpaper # else silk
inner='
mkdir -p ~/.local/state ~/.config/os-agent ~/.config/gtk-3.0
cp -r /tmp/hypr ~/.config/hypr; chmod -R u+w ~/.config/hypr
# The live configuration may be past the cutover already.
grep -q "bin/os-shell-ctl " ~/.config/hypr/config/inputs.lua || python3 -I /tmp/e2e/cutover.py ~/.config/hypr || exit 1
cat >> ~/.config/hypr/hyprland.lua <<L
hl.monitor({ output = "", mode = "1920x1200@60", position = "0x0", scale = 1.5 })
hl.config({ xwayland = { enabled = $XWAYLAND }, misc = { disable_hyprland_logo = true, disable_splash_rendering = true, force_default_wallpaper = 0, enable_anr_dialog = false } })
-- Hyprland tells hidden windows to stop drawing. Those of agents go on, so that the hub has something to show.
hl.window_rule({ match = { workspace = "r[90-99]" }, render_unfocused = true })
L
printf "[Settings]\ngtk-icon-theme-name=Papirus-Dark\n" > ~/.config/gtk-3.0/settings.ini
echo "${THEME:-light}" > ~/.local/state/system-theme
echo "{\"version\":1,\"edge\":\"bottom\",\"autoHide\":${AUTOHIDE:-false},\"windowControlsCorner\":\"right\"}" > ~/.local/state/quickshell-bar-prefs.json
echo "{\"version\":1,\"pinned\":[\"firefox\",\"org.kde.dolphin\",\"kitty\",\"org.gnome.TextEditor\",\"org.gnome.Calculator\"]}" > ~/.local/state/os-shell-pinned.json
echo "{\"defaultEngine\":\"claude\",\"engines\":{\"claude\":{\"bin\":\"/tmp/engine/fake_claude.sh\"},\"codex\":{\"bin\":\"/tmp/engine/fake_claude.sh\"}}}" > ~/.config/os-agent/config.json
. /tmp/e2e/fake-bin.sh
export DBUS_SYSTEM_BUS_ADDRESS=$(dbus-daemon --config-file=/tmp/menus-e2e/bus.conf --fork --print-address)
python3 -I /tmp/menus-e2e/fake_services.py system 2> /tmp/out/fake-system.log &
LD_PRELOAD=/tmp/bin/headless_gpu.so Hyprland > /tmp/out/hyprland.log 2>&1 & export HPID=$!
for _ in $(seq 100); do sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-*" -type s | head -1); [ -n "$sock" ] && break; sleep 0.1; done
[ -n "$sock" ] || { echo "Hyprland did not start"; tail -30 /tmp/out/hyprland.log; exit 1; }
export WAYLAND_DISPLAY=$(basename "$sock") HYPRLAND_INSTANCE_SIGNATURE=$(ls "$XDG_RUNTIME_DIR/hypr" | head -1)
for _ in $(seq 20); do hyprctl monitors | grep -q Monitor && break; hyprctl output create headless >/dev/null; sleep .3; done; sleep .7
hyprctl dismissnotify >/dev/null
~/.local/bin/hanul-ime 2> /tmp/out/ime.log &
. /tmp/e2e/lib.sh
/tmp/bin/uiui-inject move 640 300 hold 42 10 sleep 3000000 & sleep .4 # the seat keeps a pointer and a keyboard
. "/tmp/e2e/$1"; finish
'
exec timeout "${LIMIT:-170}" bwrap --ro-bind / / --dev /dev --dev-bind /dev/dri/renderD128 /dev/dri/renderD128 --proc /proc \
  --tmpfs /run --tmpfs /tmp --tmpfs /home --dir "$HOME" --bind "$out" /tmp/out \
  --bind "$out/sys/backlight" /sys/class/backlight --bind "$out/sys/power_supply" /sys/class/power_supply \
  --ro-bind "$here" /tmp/e2e --ro-bind "$root/src/menus/tests/e2e" /tmp/menus-e2e --ro-bind "$root/src/agent/tests/e2e" /tmp/engine \
  --ro-bind "$helpers" /tmp/bin --ro-bind "${HYPR_CONFIG:-$HOME/.config/hypr}" /tmp/hypr \
  --ro-bind "$plugin" "$local_/lib/lumen-glass.so" \
  --ro-bind "$shell" "$local_/bin/os-shell" --ro-bind "$ctl" "$local_/bin/os-shell-ctl" \
  --unshare-pid --unshare-ipc --unshare-net --die-with-parent --new-session --clearenv \
  --setenv PATH /tmp/fake/bin:/usr/bin:"$local_/bin" --setenv HOME "$HOME" --setenv USER "$USER" --setenv LANG ko_KR.UTF-8 --setenv TZ Asia/Seoul \
  --setenv OS_SHELL_WALLPAPER "${OS_SHELL_WALLPAPER:-silk}" --setenv THEME "${THEME:-light}" --setenv AUTOHIDE "${AUTOHIDE:-false}" --setenv LANE "${LANE:-}" --setenv EDGE "${EDGE:-}" --setenv KEEP "${KEEP:-}" --setenv XWAYLAND "$xwayland" --setenv XDG_CURRENT_DESKTOP Hyprland \
  --perms 0700 --dir /run/user/test --setenv XDG_RUNTIME_DIR /run/user/test \
  --setenv HYPRLAND_NO_SD_VARS 1 --setenv HYPRLAND_NO_SD_NOTIFY 1 "${binds[@]}" \
  --chdir "$HOME" dbus-run-session --config-file=/tmp/menus-e2e/bus.conf -- bash -c "$inner" bash "$scene"
