echo "Open and settled"
rm -f $O/engine.log; daemon; backdrop; start agent os-shell-agent-harness; sleep 1; say agent "ask 화면을 정리해 줘" 1.2
say agent hub 11.5; snap; saw agent "hub visible=1 onscreen=1 rows=1 preview=0 .*spaces=$" "a finished task, no agent space"
p0=$(stat agent hub); rest agent "hub" 3; p1=$(stat agent hub); expect "0 frames drawn ($p0, $p1)" $((p0 == p1)); saw agent "capturing=0 connected=0" "nothing captured"; shot hub-no-pip
say agent hub-hide .5; say agent quick 11.5; p0=$(stat agent quick); rest agent "quick" 3; p1=$(stat agent quick); expect "0 frames drawn ($p0, $p1)" $((p0 == p1))
inject type '<Esc>'; gone; rest agent "all hidden" 2
say agent "ask 기다려 줘" .5; say agent hub 1; inject type '<Esc>'; sleep .5; rest agent "hidden while a task runs" 3
say agent quick .8; say agent quick-hide .5; rest agent "and after the Quick Agent" 2
say agent quit .5; saw agent "exit 0" "clean exit"
