echo "Agent Hub: every line of text as it is drawn, against what it stands on, from a black page behind the glass to a white one"
. /tmp/e2e/contrast-lib.sh
say agent "ask 빌드가 왜 실패했어?" 1.2; say agent "ask 실패하는 작업" .6; say agent hub 1.2; inject move 230 $(row 1) click; inject move 20 20; sleep .6
sweep hub "title 182 165 34 21" "task 209 206 76 18" "its detail 209 224 80 15" "chosen task 209 252 104 18" "its detail 209 270 80 15" "question 416 165 150 21" "about 416 188 80 16" "tools 416 223 38 18" "answer 416 254 180 16" "code 446 289 100 17" "added line 446 310 100 17" "copy 435 378 24 18" "placeholder 430 696 96 18"
say agent quit .5; saw agent "exit 0" "clean exit"
