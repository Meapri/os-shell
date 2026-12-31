echo "lumen-id moves, frame by frame"
# With KEEP_FILMS in OUTDIR the frames stay, for looking at them
film() { # NAME SECONDS ARGS...   the glyph and its way down, from before the window appears
    local name=$1 seconds=$2; shift 2
    /tmp/bin/uiui-record 560 0 160 130 "$seconds" "$O/$name" > "$O/$name-summary.txt" & local recorder=$!
    sleep .2; rm -f /tmp/probe.in; start probe os-lock-preview --stats "$@"; wait $recorder; from[probe]=0
}
gone() { until_ '! kill -0 $pid_probe 2>/dev/null' || bad "$1" "still running"; wait $pid_probe 2>/dev/null || true; saw probe '^unlocked$' "$1"; }
film film-matched 2.6 --lumen-id matched; gone "a match opens the lock, without a password"
film film-waiting 3.4 --lumen-id matched-wait; says 'unlocked=0 .*lumenId=matched' "a match waits for a key"
still "once the checkmark has gone back up"
inject type ' '; gone "and any key opens"
film film-retry 2.8 --lumen-id not-recognized; say probe quit .2; wait $pid_probe 2>/dev/null || true
film film-scanning 3.4 --lumen-id scanning; say probe quit .2; wait $pid_probe 2>/dev/null || true
theme light; film film-matched-light 2.6 --lumen-id matched; gone "and in light"
[ -e $O/KEEP_FILMS ] || rm -f $O/film-*.raw
never probe "failed|rror" "without errors"
