echo "Agent Hub: every line of text as it is drawn, against what it stands on, from a black page behind the glass to a white one"
. /tmp/e2e/contrast-lib.sh
say agent "ask 빌드가 왜 실패했어?" 1.2; say agent "ask 실패하는 작업" .6; say agent hub 1.2; inject move 200 $(row 1) click; inject move 20 20; sleep .6
sweep hub "title 118 84 40 26" "task 148 133 90 20" "its detail 148 154 90 17" "chosen task 148 189 120 20" "its detail 148 210 90 17" "question 382 84 170 26" "about 382 113 90 17" "tools 382 150 44 20" "answer 382 190 200 18" "code 420 228 130 20" "added line 420 253 130 20" "copy 408 329 24 20" "placeholder 400 676 110 20"
say agent quit .5; saw agent "exit 0" "clean exit"
