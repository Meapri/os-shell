#!/usr/bin/env bash
# run-edges.sh OUTDIR [SCENE...]   scene-*.sh of this directory in the sandbox of os-shell's end-to-end tests, side by
# side. WINDOW_BUTTONS names the plugin to test; without it, the one that was just built. With ASAN=1 that has to be one
# built with -fsanitize=address, and the compositor runs with the sanitizer's allocator: what it finds is in OUTDIR/*/asan.*
set -euo pipefail
here=$(dirname "$(realpath "$0")"); root=$(realpath "$here/../../.."); out=$(realpath -m "$1"); shift
[ $# -gt 0 ] || set -- input places life
export WINDOW_BUTTONS=${WINDOW_BUTTONS:-$here/../build/window-buttons.so}
# The sandbox takes its scenes from its own directory, and the rest from two levels above
tree=$(mktemp -d); trap 'rm -rf "$tree"' EXIT
mkdir -p "$tree/tests" "$out"; cp -r "$root/tests/e2e" "$tree/tests/e2e"; for part in menus agent; do mkdir -p "$tree/src/$part/tests"; cp -r "$root/src/$part/tests/e2e" "$tree/src/$part/tests/"; done
cp "$here"/*.sh "$tree/tests/e2e/"
[ -z "${ASAN:-}" ] || sed -i "s|^LD_PRELOAD=/tmp/bin/headless_gpu.so Hyprland|ASAN_OPTIONS=detect_leaks=0:log_path=/tmp/out/asan:alloc_dealloc_mismatch=0 LD_PRELOAD=$(${CXX:-g++} -print-file-name=libasan.so):/tmp/bin/headless_gpu.so Hyprland|" "$tree/tests/e2e/sandbox.sh"
${CC:-cc} -O2 -Wall -Wextra "$here/remap.c" -o "$tree/tests/e2e/remap" $(pkg-config --cflags --libs xcb)
JOBS=${JOBS:-3} bash "$tree/tests/e2e/run-integrated.sh" "$out" "$@"
