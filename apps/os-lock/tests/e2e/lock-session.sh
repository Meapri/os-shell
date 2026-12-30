#!/usr/bin/env bash
# lock-session.sh [OS_LOCK] [OUTDIR] [SCENE...]   the real os-lock on ext-session-lock-v1 (default: the installed one)
#
# Every scene has a sandbox and a Hyprland of its own (../sandbox.sh): the live session is never locked. /etc/pam.d
# is private, too, with the structure of the system's but the password "opensesame", so no attempt counts for
# the real account.
set -euo pipefail
here=$(dirname "$(realpath "$0")"); lock=$(realpath "${1:-$HOME/.local/bin/os-lock}"); out=$(realpath -m "${2:-/tmp/os-lock-session}")
shift $(( $# > 2 ? 2 : $# )); [ $# -gt 0 ] || set -- session pam ends lumen
code=0; pids=()
for s in "$@"; do
    rm -rf "${out:?}/$s"; mkdir -p "$out/$s/pam.d"
    printf '%s\n' '#!/bin/sh' '[ "$(tr -d "\0")" = opensesame ]' > "$out/$s/check.sh"; chmod +x "$out/$s/check.sh"
    echo 'auth include login' > "$out/$s/pam.d/hyprlock"
    printf '%s\n' 'auth [success=1 default=ignore] pam_exec.so expose_authtok quiet /tmp/out/check.sh' \
        'auth requisite pam_deny.so' 'auth required pam_permit.so' 'account required pam_permit.so' > "$out/$s/pam.d/login"
    printf '%s\n' 'auth required pam_deny.so' 'account required pam_deny.so' > "$out/$s/pam.d/other"
    bash "$here/../sandbox.sh" "$lock" "$out/$s" "e2e/scene-$s.sh" --ro-bind "$out/$s/pam.d" /etc/pam.d \
        --ro-bind "${HANUL_IME:-$HOME/.local/bin/hanul-ime}" /tmp/hanul-ime > "$out/$s/result.txt" 2>&1 & pids+=($!)
done
for i in "${!pids[@]}"; do wait "${pids[i]}" || code=1; done
for s in "$@"; do echo "== $s"; grep -E '^ {2,}|passed|did not start' "$out/$s/result.txt" || tail -5 "$out/$s/result.txt"; done
exit $code
