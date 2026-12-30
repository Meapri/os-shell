echo "a refusal and the way out, frame by frame"
lock --delay 150
refuses "a wrong password moves nothing"
/tmp/bin/uiui-record 440 100 400 180 1.4 $O/fade > $O/fade-summary.txt & sleep .3; inject type 'lumen<Enter>'; wait $!
rm $O/fade.raw; yes_ "the right password unlocks" 'grep -q "^unlocked" $O/probe.log'
