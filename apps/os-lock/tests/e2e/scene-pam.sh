. /tmp/tests/e2e/session-helpers.sh
echo "as Super+L starts it: no arguments, PAM (a private configuration)"
start back uiui-probe window; say back text
printf '%s\n' '#!/bin/sh' '/tmp/os-lock > /tmp/out/bound.log 2>&1; echo $? > /tmp/out/bound.code' > /tmp/bound.sh; chmod +x /tmp/bound.sh
hyprctl eval 'hl.bind("SUPER + L", hl.dsp.exec_cmd("/tmp/bound.sh"))' > /dev/null
/tmp/bin/uiui-inject hold 125 900 & super=$!; sleep .2; /tmp/bin/uiui-inject hold 38 600; wait $super
yes_ "Super+L locks" '(( $(locked) == 1 ))'; sleep 2; shot pam-locked
pid_probe=$(pgrep -x os-lock); expect "one os-lock" "$(pgrep -xc os-lock) == 1"
settle_minute 53; rest probe "locked" 3
/tmp/bin/uiui-inject type 'hunter2<Enter>'; sleep 1.5; shot pam-denied
expect "a wrong password does not open it" "$(locked) == 1"
/tmp/bin/uiui-inject type 'opensesame<Enter>'; yes_ "the right one does" '(( $(locked) == 0 ))'
yes_ "and it ends with 0" '[ "$(cat $O/bound.code 2>/dev/null)" = 0 ]'
expect "silently" "$(wc -c < $O/bound.log) == 0"
say back field; saw back "text=\[\]" "nothing reached the window"

echo "the L is held while the lock appears"
rm $O/bound.code; /tmp/bin/uiui-inject hold 125 2500 & super=$!; sleep .2; /tmp/bin/uiui-inject hold 38 2200; wait $super
yes_ "locked" '(( $(locked) == 1 ))'; sleep .5; shot pam-held
/tmp/bin/uiui-inject type 'opensesame<Enter>'; yes_ "it is not part of the password" '(( $(locked) == 0 ))'
