# Sourced by the scenes of the real lock, after ../helpers.sh.
exec {fd_probe}> /dev/null
session() { # LABEL ARGS...   locks, and waits for the compositor to confirm it
    local label=$1; shift; rm -f /tmp/probe.in; exec {fd_probe}>&-
    start probe os-lock "$@"; from[probe]=0; yes_ "$label" '(( $(locked) == 1 ))'
}
left() { # CODE LABEL   it ends by itself
    local code; until_ '! kill -0 $pid_probe 2>/dev/null' || { bad "$2" "still running"; return; }
    wait $pid_probe; code=$?; expect "$2, with exit status $code" "$code == $1"
}
