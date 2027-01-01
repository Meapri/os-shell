. /tmp/tests/e2e/session-helpers.sh
echo "another program has the lock"
start other uiui-lock; say other lock 2; expect "locked by it" "$(locked) == 1"
timeout 5 /tmp/os-lock --mock-password secret > $O/refused.log 2>&1; code=$?
expect "os-lock gives up with $code: $(cat $O/refused.log)" "$code == 1"
expect "the lock is untouched" "$(locked) == 1"
say other unlock .5; say other quit .4; expect "open again" "$(locked) == 0"

echo "it is killed"
session "locked" --mock-password secret; sleep 1; kill -9 $pid_probe; sleep .4
expect "the session stays locked" "$(locked) == 1"
hyprctl eval 'hl.config({ misc = { allow_session_lock_restore = true } })' > /dev/null
session "a new one takes over" --mock-password secret --stats; yes_ "confirmed" 'grep -q "^locked after" $O/probe.log'
# At once, as the session is locked already. Keys get there with its first frame.
yes_ "and draws" '(( $(stat probe presents) + 0 > 0 ))'
inject type 'secret<Enter>'; yes_ "and unlocks" '(( $(locked) == 0 ))'; left 0 "ends"

echo "the password comes at once"
session "locked" --mock-password secret; inject type 'secret<Enter>'; yes_ "it unlocks all the same" '(( $(locked) == 0 ))'; left 0 "ends"

echo "the compositor ends, as at logout"
session "locked" --mock-password secret; sleep 1; kill $HPID
left 1 "os-lock does not hang"
sleep 100 & HPID=$! # what `finish` looks at
