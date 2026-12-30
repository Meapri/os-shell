echo "Agent Hub"
rm -f $O/engine.log; /tmp/hanul-ime 2> $O/ime.log & daemon; backdrop
start agent os-shell-agent-harness; sleep .6
say agent "ask 길게 설명해 줘" .3; say agent "ask 화면을 정리해 줘" .3; say agent "ask 실패하는 작업" .3; say agent "ask 기다려 줘" .8
/tmp/test-window > $O/window.log 2>&1 & w=uiui-kitgallery; mapped $w; to_space $w 91; expect "a window lives on Space 91" $(( $(where $w) == 91 ))
say agent stats; saw agent "requested=0 received=0 capturing=0 connected=0" "nothing is captured before the hub opens"
say agent hub 1.2; snap; saw agent "hub visible=1 onscreen=1 rows=4 preview=91 previewframes=[1-9].*spaces=91," "four tasks and the live preview of Space 91"
say agent stats; saw agent "capturing=1 connected=1" "captured while it shows"
inject move 200 $(row 3) click; until_saw "hub .*bytes=[0-9]{3,}" 6 "the long answer"
inject move 201 $(row 0) click; snap; saw agent "hub .*bytes=[1-9]" "a running task"; shot hub-running
inject move $HUB_SEND click; until_saw "hub .*rows=4 .*status=(cancelled|canceled) " 4 "the stop button ends it"
inject hold 108 30; until_saw "hub .*status=error" 2 "the down arrow goes to the next task"; inject hold 103 30; until_saw "hub .*status=(cancelled|canceled)" 2 "and the up arrow back"

echo "Following up"
inject move 200 $(row 3) click; inject move $HUB_FIELD click type '<Hangul>dldjtj'; snap; saw agent "hub .*text=\[이어\] preedit=\[서\]" "Hangul in the hub"
inject type '<Enter>'; until_saw "hub .*rows=5 .*text=\[\] preedit=\[\]" 4 "a new task"; sleep .6; snap; saw agent "hub .*bytes=15 " "is selected and answers"
engine "resume=s-[0-9]+ [^-]*이어서" "in the session of the long one"

echo "Agent Space"
# Never twice at the same point: Hyprland leaves out a motion to where the last one went, even after an enter elsewhere.
inject move 712 393 click; sleep .8; snap; saw agent "hub visible=0 onscreen=0" "bringing the window closes the hub"; expect "it is on the current space" $(( $(where $w) == 1 ))
say agent stats; saw agent "capturing=0 connected=0" "and ends the capture"
to_space $w 91; ticker; say agent hub 1; shot hub-two-windows; inject move 713 437 click; sleep .8
expect "the second window's line brings that one" $(( $(where ticker) == 1 && $(where $w) == 91 )); kill $tick; sleep .4
to_space $w 95; say agent hub 1; snap; saw agent "preview=95 .*spaces=95," "it follows the window to Space 95"
to_space $w 1; snap .4; saw agent "preview=0 .*spaces=$" "without one the conversation takes its place"; say agent stats; saw agent "capturing=0" "and nothing is captured"
to_space $w 95; snap .6; saw agent "preview=95 .*spaces=95," "and it comes back"
inject move 454 446 click; sleep .8; snap; saw agent "hub visible=0 onscreen=0" "going there closes the hub"
expect "Space 95 is active" $(( $(hyprctl activeworkspace -j | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])') == 95 ))
hyprctl dispatch 'hl.dsp.focus({ workspace = 1 })' > /dev/null; sleep .3
say agent hub 1; inject type '<Esc>'; sleep .4; snap; saw agent "hub visible=0 onscreen=0" "Escape closes it"
say agent hub .8; inject move $HUB_NEW click; sleep .8; snap; saw agent "quick visible=1 onscreen=1" "the new-question button opens the Quick Agent"; saw agent "hub visible=0" "instead of the hub"
say agent quit .6; saw agent "after shutdown capturing=0" "capture is off after shutdown"; saw agent "exit 0" "clean exit"
