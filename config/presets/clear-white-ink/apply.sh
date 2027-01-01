#!/usr/bin/env bash
# Restore the "clear-white-ink" Liquid Glass preset cleanly.
set -euo pipefail
dir=$(dirname "$(realpath "$0")")
mkdir -p "$HOME/.config/hypr/config" "$HOME/.local/state"
cp "$dir/lumenglass.lua" "$HOME/.config/hypr/config/lumenglass.lua"
printf '0.50\n' > "$HOME/.local/state/glass-tint"
if command -v hyprctl >/dev/null 2>&1; then
    hyprctl reload >/dev/null
fi
echo "Applied preset: clear-white-ink"
