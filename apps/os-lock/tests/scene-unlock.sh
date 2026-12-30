echo "typing, checking, unlocking"
lock --password 'Pa55word' --delay 700
inject type 'Pa5'; says 'dots=3' "three dots"
inject type '<BS>'; says 'dots=2' "Backspace takes one"
inject type '<Esc>'; says 'dots=0' "Escape clears"
inject type 'abcdefghijklmnopqrstuvwxyz'; says 'dots=18' "a long one fills the field"; sleep .4; shot long
inject type '<Esc>nope<Enter>'; says 'checking=1' "Enter checks"; shot checking
says 'checking=0 .*failures=1' "a wrong password is refused"
for i in 2 3; do inject type 'nope<Enter>'; says "checking=0 .*failures=$i" "failure $i"; done
says 'cooling=1 .*5초 후' "the third one asks to wait"; shot cooldown
inject type 'Pa55word<Enter>'; says 'cooling=1 .*failures=3 dots=8' "typing goes on meanwhile"
TRIES=80 says 'cooling=0' "the pause ends"; sleep .3
press submit; sleep .2; says 'checking=1|unlocked=1' "the arrow submits"
yes_ "the right password unlocks" 'grep -q "^unlocked" $O/probe.log'
yes_ "and the preview ends" '! kill -0 $pid_probe 2>/dev/null'
