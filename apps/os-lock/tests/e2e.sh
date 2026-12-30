#!/usr/bin/env bash
# e2e.sh PREVIEW OUTDIR [SCENE...]   every scene in its own sandbox (sandbox.sh), pictures into OUTDIR
here=$(dirname "$(realpath "$0")"); preview=$1; out=$2; shift 2
[ $# -gt 0 ] || set -- minute idle pictures unlock controls motion looks looks-light lumen-id lumen-rest lumen-motion
code=0; pids=()
for s in "$@"; do mkdir -p "$out/$s"; bash "$here/sandbox.sh" "$preview" "$out/$s" "scene-$s.sh" > "$out/$s/result.txt" 2>&1 & pids+=($!); done
for i in "${!pids[@]}"; do wait "${pids[i]}" || code=1; done
for s in "$@"; do echo "== $s"; grep -E '^ {2,}|passed|did not start' "$out/$s/result.txt"; done
cp "$out"/pictures/lock-*.png "$out/" 2>/dev/null
exit $code
