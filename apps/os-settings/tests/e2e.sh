#!/usr/bin/env bash
# e2e.sh BINARY OUTDIR [SCENE...]   every scene in its own sandbox (sandbox.sh), pictures into OUTDIR
here=$(dirname "$(realpath "$0")"); binary=$1; out=$2; shift 2
[ $# -gt 0 ] || set -- measure lifecycle pictures controls held listeners reopen bluetooth input system lumen lumen-ends lumen-dark
code=0
scene() { mkdir -p "$out/$1"; bash "$here/sandbox.sh" "$binary" "$out/$1" "scene-$1.sh" > "$out/$1/result.txt" 2>&1; }
report() { echo "== $1"; grep -E '^ {2,}|passed|did not start' "$out/$1/result.txt"; }
# Times are only worth something on a machine that is otherwise at rest.
if [ "$1" = measure ]; then scene measure || code=1; report measure; shift; fi
pids=(); for s in "$@"; do scene "$s" & pids+=($!); done
for i in "${!pids[@]}"; do wait "${pids[i]}" || code=1; done
for s in "$@"; do report "$s"; done
cp "$out"/*/settings-*.png "$out/" 2>/dev/null
exit $code
