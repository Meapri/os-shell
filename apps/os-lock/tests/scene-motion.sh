echo "the shake and the way out, frame by frame"
lock --delay 150
shakes "a wrong password shakes the field both ways"
/tmp/bin/uiui-record 440 60 400 200 1.4 $O/fade > $O/fade-summary.txt & sleep .3; inject type 'lumen<Enter>'; wait $!
rm $O/fade.raw; yes_ "the right password unlocks" 'grep -q "^unlocked" $O/probe.log'
