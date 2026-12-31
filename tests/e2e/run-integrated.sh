#!/usr/bin/env bash
# run-integrated.sh OUTDIR [SCENE...]   tests the installed ~/.local/bin/os-shell as a whole.
#
# Each scene has its own sandbox (sandbox.sh); the live session is never involved. Scenes run side by side, except
# `measure`, whose numbers need the machine for themselves. VK_LAYERS names a directory with the Khronos
# validation layer, for `validate`. OS_SHELL, OS_SHELL_CTL, OS_LOCK, OS_SETTINGS,
# LUMEN_GLASS and WINDOW_BUTTONS test other files than the installed ones, HYPR_CONFIG another ~/.config/hypr.
set -uo pipefail
here=$(dirname "$(realpath "$0")"); out=$(realpath -m "$1"); shift
[ $# -gt 0 ] || set -- bar popups system agent keys peek appear windows titlebars unlock validate pictures measure
for needed in bwrap grim kitty alacritty Hyprland jq notify-send; do command -v $needed > /dev/null || { echo "skipped: $needed is missing"; exit 77; }; done
mkdir -p "$out"
one() { bash "$here/sandbox.sh" "$out/$1" "scene-$1.sh" 2>&1 | grep -avE '^$|dbus-daemon|portal' > "$out/$1.txt"; }
alone=; for scene in "$@"; do
    [ $scene = measure ] && { alone=1; continue; }
    while (( $(jobs -rp | wc -l) >= ${JOBS:-3} )); do wait -n; done
    one $scene &
done; wait
[ -n "$alone" ] && one measure
code=0; for scene in "$@"; do echo "== $scene"; cat "$out/$scene.txt"; tail -1 "$out/$scene.txt" | grep -q ' 0 failed$' || code=1; done
exit $code
