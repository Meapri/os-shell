echo "Agent Hub"
rm -f $O/engine.log; /tmp/hanul-ime 2> $O/ime.log & daemon; backdrop
start agent os-shell-agent-harness; sleep .6
say agent "ask 길게 설명해 줘" .3; say agent "ask 화면을 정리해 줘" .3; say agent "ask 실패하는 작업" .3; say agent "ask 기다려 줘" .8
/tmp/test-window > $O/window.log 2>&1 & sleep 1.5; w=uiui-kitgallery; to_space $w 91; expect "a window lives on Space 91" $(( $(where $w) == 91 ))
say agent stats; saw agent "requested=0 received=0 capturing=0 connected=0" "nothing is captured before the hub opens"
say agent hub 1.2; snap; saw agent "hub visible=1 onscreen=1 rows=4 preview=91 previewframes=[1-9].*spaces=91," "four tasks and the live preview of Space 91"
say agent stats; saw agent "capturing=1 connected=1" "captured while it shows"
inject move 330 401 click; until_saw "hub .*bytes=[0-9]{3,}" 6 "the long answer"; inject move 640 760; sleep 1.5; shot agent-hub-light
theme dark; sleep .7; shot agent-hub-dark-pip
inject move 330 197 click; snap; saw agent "hub .*bytes=[1-9]" "a running task"; shot hub-running
inject move 460 212 click; sleep 1; snap; shot hub-cancelled; until_saw "hub .*rows=4" 1 "cancelled from its row"

echo "Following up"
inject move 330 401 click; inject move 800 662 click type '<Hangul>dldjtj'; snap; saw agent "hub .*text=\[이어\] preedit=\[서\]" "Hangul in the hub"
inject type '<Enter>'; until_saw "hub .*rows=5 .*text=\[\] preedit=\[\]" 4 "a new task"; sleep .6; snap; saw agent "hub .*bytes=15 " "is selected and answers"
engine "resume=s-[0-9]+ [^-]*이어서" "in the session of the long one"

echo "Agent Space"
inject move 944 309 click; sleep .8; snap; saw agent "hub visible=0 onscreen=0" "bringing the window closes the hub"; expect "it is on the current space" $(( $(where $w) == 1 ))
say agent stats; saw agent "capturing=0 connected=0" "and ends the capture"
to_space $w 91; ticker; say agent hub 1; inject move 944 250 click; sleep .4; shot hub-two-windows; inject move 944 309 click; sleep .8
expect "the second window's chip chooses what is brought" $(( $(where ticker) == 1 && $(where $w) == 91 )); kill $tick; sleep .4
to_space $w 95; say agent hub 1; snap; saw agent "preview=95 .*spaces=95," "it follows the window to Space 95"
inject move 944 342 click; sleep .8; snap; saw agent "hub visible=0 onscreen=0" "going there closes the hub"
expect "Space 95 is active" $(( $(hyprctl activeworkspace -j | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])') == 95 ))
hyprctl dispatch 'hl.dsp.focus({ workspace = 1 })' > /dev/null; sleep .3
say agent hub 1; inject move 1070 128 click; sleep .4; snap; saw agent "hub visible=0 onscreen=0" "the close button"
say agent hub .8; inject move 1004 128 click; sleep .8; snap; saw agent "quick visible=1 onscreen=1" "+ 새 작업 opens the Quick Agent"; saw agent "hub visible=0" "instead of the hub"
say agent quit .6; saw agent "after shutdown capturing=0" "capture is off after shutdown"; saw agent "exit 0" "clean exit"
