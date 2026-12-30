echo "Doing nothing"
rm -f $O/engine.log; daemon; backdrop; ticker
start agent os-shell-agent-harness; sleep 1
rest agent "never opened" 2; expect "no surface" $(( $(layers os-) == 0 ))
say agent "ask 화면을 정리해 줘" 1.2

echo "Hidden, while the window on Space 91 keeps changing"
say agent hub 1.2; r0=$(stat agent received); sleep 1; r1=$(stat agent received); expect "open: frames keep coming ($r0, $r1)" $((r1 > r0))
saw agent "capturing=1 connected=1" "capturing"
inject type '<Esc>'; say agent stats 0; sleep .02; saw agent "capturing=0" "Escape stops the capture at once"
q0=$(stat agent requested); sleep .5; say agent stats; saw agent "requested=$q0 .*capturing=0 connected=0" "no further frame, and its Wayland connection is gone"
snap; saw agent "hub visible=0 onscreen=0" "hidden"; expect "no surface" $(( $(layers os-) == 0 ))
p0=$(stat agent hub); rest agent "hidden" 3; p1=$(stat agent hub); expect "0 frames drawn ($p0, $p1)" $((p0 == p1))
say agent hub .3; say agent hub-hide .6; say agent stats; saw agent "capturing=0 connected=0" "hide() during the fade in"
say agent hub .05; say agent hub-hide .05; say agent hub 1; snap; saw agent "hub visible=1 onscreen=1 .*preview=91" "reopened during the fade out"
say agent hub-hide .6; say agent stats; saw agent "capturing=0 connected=0" "and closed again"

echo "Open and settled"
kill $tick; sleep .6; say agent hub 11.5; snap; saw agent "hub visible=1 onscreen=1 rows=1 preview=0 .*spaces=$" "a finished task, no agent space"
p0=$(stat agent hub); rest agent "hub" 3; p1=$(stat agent hub); expect "0 frames drawn ($p0, $p1)" $((p0 == p1)); saw agent "capturing=0 connected=0" "nothing captured"; shot hub-no-pip
say agent hub-hide .5; say agent quick 11.5; p0=$(stat agent quick); rest agent "quick" 3; p1=$(stat agent quick); expect "0 frames drawn ($p0, $p1)" $((p0 == p1))
inject type '<Esc>'; sleep .5; expect "no surface" $(( $(layers os-) == 0 )); rest agent "all hidden" 2
say agent quit .5; saw agent "exit 0" "clean exit"
