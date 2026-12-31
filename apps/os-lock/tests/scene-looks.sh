echo "every look there is, in ${THEME:=dark}"
theme "$THEME"; sleep .3
leave() { say probe quit .2; wait $pid_probe 2>/dev/null || true; }
lock --lumen-id scanning; away; settle_minute 45; says 'lumenId=scanning' "scanning"; sleep .4; shot $THEME-scanning
press power/off; away; says 'hint=\[한 번 더' "power asks"; sleep .4; shot $THEME-power-confirm; inject type '<Esc>'
play; says 'media=1' "music"; sleep .6; shot $THEME-music
inject type 'abcdef'; says 'dots=6' "typing"; sleep .6; shot $THEME-typing-music
kill $PLAYER; says 'media=0' "silence"; sleep .4; shot $THEME-typing
inject type '<Enter>'; says 'failures=1' "refused"; sleep .6; shot $THEME-refused; leave
lock --lumen-id not-recognized; away; says 'lumenId=not_recognized' "not recognized"; sleep 1.6; shot $THEME-not-recognized; leave
lock --lumen-id matched-hold; away; says 'lumenId=matched' "matched"; sleep .8; shot $THEME-matched; leave
lock --lumen-id matched-wait; away; says 'lumenId=matched' "matched, and waiting for a key"; sleep 1.6; shot $THEME-waiting; leave
cp /tmp/cover.png ~/.face; lock; away; sleep .4; shot $THEME-avatar
never probe "failed|rror" "without errors"
