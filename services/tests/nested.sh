#!/bin/bash
# Runs a command inside its own Hyprland: nested.sh <command…>
# The nested compositor opens silently on Agent Space 99 of the running session, draws to a headless
# output and is gone afterwards. It has its own XDG_RUNTIME_DIR, so nothing reaches the desktop.
[ -n "$HYPRLAND_INSTANCE_SIGNATURE" ] && [ -n "$WAYLAND_DISPLAY" ] || { echo "skipped: no Hyprland session"; exit 77; }
case $WAYLAND_DISPLAY in /*) host=$WAYLAND_DISPLAY ;; *) host=$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY ;; esac
dir=$(mktemp -d /tmp/os-nested-XXXXXX)
mkdir -m 700 "$dir/run"
trap '[ -s "$dir/pid" ] && kill "$(cat "$dir/pid")" 2>/dev/null; sleep 0.3; rm -rf "$dir"' EXIT

cat > "$dir/hyprland.lua" <<'L'
hl.config({
    misc = { disable_hyprland_logo = true, disable_splash_rendering = true, focus_on_activate = true },
    animations = { enabled = false },
    general = { layout = "scrolling", gaps_in = 0, gaps_out = 0, border_size = 0 },
    decoration = { rounding = 0, shadow = { enabled = false }, blur = { enabled = false } },
})
hl.monitor({ output = "T1", mode = "1920x1080@60", position = "0x0", scale = 1 })
-- What hmp.lua does with minimize requests, in short
hl.on("window.minimize", function(w, minimized)
    if minimized == false or not w or not w.mapped then return end
    hl.dispatch(hl.dsp.window.move({ workspace = "special:bubble", window = "address:" .. w.address, follow = false }))
end)
L
cat > "$dir/start.sh" <<L
#!/bin/sh
echo \$\$ > $dir/pid
exec env -u DISPLAY -u HYPRLAND_INSTANCE_SIGNATURE -u NOTIFY_SOCKET LIBSEAT_BACKEND=seatd SEATD_SOCK=/nonexistent \
  WAYLAND_DISPLAY=$host XDG_RUNTIME_DIR=$dir/run DBUS_SESSION_BUS_ADDRESS='${DBUS_SESSION_BUS_ADDRESS:-unix:path=/nonexistent}' \
  HYPRLAND_NO_SD_NOTIFY=1 HYPRLAND_NO_SD_VARS=1 HYPRLAND_NO_SD_TARGET=1 HYPRLAND_NO_CRASHREPORTER=1 \
  timeout 60 Hyprland -c $dir/hyprland.lua > $dir/log 2>&1
L
chmod +x "$dir/start.sh"
hyprctl dispatch "hl.dsp.exec_cmd(\"$dir/start.sh\", { workspace = \"99 silent\" })" > /dev/null || exit 1

export XDG_RUNTIME_DIR=$dir/run
for _ in $(seq 100); do
    HYPRLAND_INSTANCE_SIGNATURE=$(ls "$dir/run/hypr" 2>/dev/null | head -1)
    export HYPRLAND_INSTANCE_SIGNATURE
    [ -n "$HYPRLAND_INSTANCE_SIGNATURE" ] && hyprctl -j monitors 2>/dev/null | grep -q '"name"' && break
    sleep 0.05
done
hyprctl output create headless T1 > /dev/null || { cat "$dir/log"; exit 1; }
hyprctl eval 'hl.monitor({ output = "WAYLAND-1", disabled = true })' > /dev/null
WAYLAND_DISPLAY=$(basename "$(ls "$dir"/run/wayland-*[0-9] | head -1)")
export WAYLAND_DISPLAY
for _ in $(seq 60); do
    [ "$(hyprctl -j monitors | grep -c '"name": "WAYLAND-1"')" = 0 ] && break
    sleep 0.05
done
hyprctl dispatch 'hl.dsp.focus({ workspace = 1 })' > /dev/null
"$@"
