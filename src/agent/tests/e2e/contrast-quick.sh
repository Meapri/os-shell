echo "Quick Agent: every line of text as it is drawn, against what it stands on, from a black page behind the glass to a white one"
. /tmp/e2e/contrast-lib.sh
say agent quick 1; until_saw "quick visible=1 .*online=1" 8 "Quick Agent"; sleep .6
sweep empty "title 756 629 150 21" "context 756 652 100 16" "chosen lane 776 586 26 18" "other lane 842 586 26 18" "placeholder 812 696 96 18" "send 1034 696 18 18" "plus 764 696 18 18"
inject move $PLUS click; inject move 20 21; sleep .6
sweep options "heading 756 462 60 18" "source 784 495 56 18" "sign 756 496 18 16" "engine 756 645 26 18" "chosen engine 880 645 40 18" "other engine 944 645 40 18"
inject type '<Esc>'; say agent "quick 빌드가 왜 실패했어?"; inject type '<Enter>'; until_saw "quick .*activity=\[완료 · 도구 2회" 14 "an answer"; sleep .5
sweep conversation "question 756 380 150 21" "context 756 403 100 16" "answer 756 434 180 16" "number 756 504 10 17" "code 786 483 100 17" "added line 786 504 100 17" "copy 775 568 24 18" "to the hub 840 568 76 18"
say agent quit .5; saw agent "exit 0" "clean exit"
