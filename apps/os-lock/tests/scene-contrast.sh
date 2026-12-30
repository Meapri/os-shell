echo "pictures to measure contrast in: contrast.py OUTDIR"
theme "${THEME:=dark}"; sleep .2
lock --delay 300; away; settle_minute 45; contrast rest
inject type 'abcdefgh'; sleep .5; contrast typed; inject type '<Esc>'
play; says 'media=1' "a player appears"; sleep .6; contrast media
press media/next; away; sleep .5; contrast long
open_power; away; contrast power; press power/off; away; sleep .3; contrast confirm; inject type '<Esc>'
inject type 'wrong'; inject hold 58 40; inject hold 28 30; says 'failures=1' "refused"; inject hold 58 40; sleep .4; contrast error
say probe quit .2; wait $pid_probe 2>/dev/null || true
for mode in face-detected matched-wait not-recognized timeout; do
    lock --lumen-id $mode; away; sleep .8; contrast $mode; say probe quit .2; wait $pid_probe 2>/dev/null || true
done
