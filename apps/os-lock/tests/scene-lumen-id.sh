echo "lumen-id, in every state, dark and light"
leave() { say probe quit .2; wait $pid_probe 2>/dev/null || true; theme dark; }
lock --lumen-id scanning
away; says 'lumenId=scanning' "scans right away"; sleep .4; shot lumen-dark-scanning
theme light; says 'light=1 .*lumenId=scanning' "follows the light theme"; sleep .8; shot lumen-light-scanning
inject type 'nope<Enter>'; says 'failures=1 .*lumenId=timeout' "a password ends the scan"; sleep .8; shot lumen-light-error; leave

lock --lumen-id face-detected
away; says 'lumenId=face_detected' "locks on to a face"; sleep .6; shot lumen-dark-face-detected
theme light; sleep .8; shot lumen-light-face-detected; leave

lock --lumen-id matched-hold
away; says 'lumenId=matched' "shows the checkmark"; sleep .5; shot lumen-dark-matched
theme light; sleep .8; shot lumen-light-matched; leave

lock --lumen-id not-recognized
away; says 'lumenId=not_recognized' "offers to try again"; sleep 1.3; shot lumen-dark-retry
theme light; sleep .8; shot lumen-light-retry; theme dark; sleep .3
press lumen-id; away; says 'lumenId=(scanning|face_detected)' "a click on it scans again"
says 'lumenId=not_recognized' "and fails again"; sleep .6
press retry; away; says 'lumenId=(scanning|face_detected)' "so does a click on the words"; leave
never probe "failed|rror" "without errors"
