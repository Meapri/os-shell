echo "Quick Agent: every line of text as it is drawn, against what it stands on, from a black page behind the glass to a white one"
. /tmp/e2e/contrast-lib.sh
say agent quick 1; until_saw "quick visible=1 .*online=1" 8 "Quick Agent"; sleep .6
sweep empty "title 780 594 180 26" "context 780 623 110 17" "chosen lane 804 543 32 20" "other lane 884 543 32 20" "placeholder 850 676 110 20" "send 1096 676 20 20" "plus 792 676 20 20"
inject move $PLUS click; inject move 20 21; sleep .6
sweep options "heading 780 390 70 20" "source 812 430 60 20" "sign 780 430 20 20" "engine 780 613 30 20" "chosen engine 918 613 40 20" "other engine 994 613 40 20"
inject type '<Esc>'; say agent "quick 빌드가 왜 실패했어?"; inject type '<Enter>'; until_saw "quick .*activity=\[완료 · 도구 2회" 14 "an answer"; sleep .5
sweep conversation "question 780 318 170 26" "context 780 347 110 17" "answer 780 382 200 18" "number 780 463 12 20" "code 818 438 130 20" "added line 818 463 130 20" "copy 806 539 24 20" "to the hub 880 539 90 20"
say agent quit .5; saw agent "exit 0" "clean exit"
