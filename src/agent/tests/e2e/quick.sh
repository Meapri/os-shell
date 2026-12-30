echo "Quick Agent"
rm -f $O/engine.log; /tmp/hanul-ime 2> $O/ime.log & daemon; backdrop
start agent os-shell-agent-harness; sleep .8
say agent quick 1; until_saw "quick visible=1 onscreen=1 online=1 deep=0 .*engine=claude window=1 selection=1 clipboard=0 screenshot=0" 5 "opens online with the usual context"
expect "one surface" "$(layers os-quick-agent)"

echo "Hangul through the options"
inject type '<Hangul>dkssud'; snap; saw agent "text=\[안\] preedit=\[녕\]" "composing"
inject move $(lane deep $IDLE) click; snap .5; saw agent "deep=1 .*text=\[안\] preedit=\[녕\]" "깊게: the syllable is still being composed"
inject type 'gk'; snap; saw agent "text=\[안녕\] preedit=\[하\]" "and the next one follows it"
inject move $(lane fast $IDLE) click; snap .5; saw agent "deep=0 .*text=\[안녕\] preedit=\[하\]" "빠르게"
inject type '<BS>'; snap; saw agent "text=\[안녕\] preedit=\[ㅎ\]" "Backspace still edits the same syllable"
inject type 'k'; inject move $PLUS click; sleep .5; inject move $CODEX click; snap .5; saw agent "engine=codex .*text=\[안녕\] preedit=\[하\]" "Codex"
inject move $CLAUDE click; snap .5; saw agent "engine=claude .*preedit=\[하\]" "Claude"
inject move $CLIPBOARD click; snap .5; saw agent "clipboard=1 .*text=\[안녕\] preedit=\[하\]" "a context switch"
inject move 1098 529 click; inject type 'tpdy'; sleep .4; snap; saw agent "clipboard=0 .*text=\[안녕하세\] preedit=\[요\]" "the whole word"
inject move 640 720; sleep .3; shot quick-options

echo "Asking"
inject move $SEND click; snap .3; saw agent "text=\[\] preedit=\[\]" "the send button leaves nothing behind"
until_saw "quick .*expanded=1.*activity=\[완료" 5 "an answer"
engine "안녕하세요" "the engine got the last syllable too"; engine "작업 창" "and the current window"
inject type 'gk<BS><BS>'; snap; saw agent "text=\[\]" "no ghost syllable afterwards"
inject type 'rlfrp tjfaudgo wnj<Enter>'
until_saw "quick .*activity=\[실행 중 · " 3 "the running tool shows"; until_saw "quick .*bytes=[4-9][0-9][0-9]" 8 "and the answer streams in"
a=$(recent agent | sed -n 's/^quick.*bytes=//p'); sleep .5; snap; b=$(recent agent | sed -n 's/^quick.*bytes=//p'); expect "it grows ($a, $b bytes)" $((b > a))
until_saw "quick .*activity=\[완료 · 도구 3회" 12 "until it is done"; sleep .4; shot quick-done
id=$(field task); n=$(grep -c "^resume=s-" $O/engine.log)
inject type 'dldjtj<Enter>'; until_saw "quick .*bytes=15 *$" 6 "a follow-up"
expect "resumes the session" $(( $(grep -c "^resume=s-" $O/engine.log) > n ))
inject type 'rlekfu<Enter>'; until_saw "quick .*activity=\[실행 중 · Bash" 5 "a task that keeps running"
inject move $SEND click; until_saw "quick .*activity=\[취소" 4 "the send button stops it"; sleep .3; shot quick-stopped
id=$(field task); inject move 926 441 click; sleep .6
until_saw "hub visible=1 onscreen=1" 2 "작업에서 열기 opens the hub"; saw agent "quick visible=0 onscreen=0" "in place of the panel"; saw agent "hub .*task=\[$id\]" "at the same task"
inject type '<Esc>'; sleep .4; snap; saw agent "hub visible=0 onscreen=0" "Escape closes it"
say agent quick .8; inject type 'dkssud<Enter>'; until_saw "quick .*expanded=1.*activity=\[완료" 5 "another"; sleep .3; inject move 1111 277 click; snap .4; saw agent "expanded=0" "the new-question button starts over"

echo "Without the daemon"
kill $daemon; sleep .6; snap; saw agent "quick visible=1 onscreen=1 online=0" "offline"; shot quick-offline
say agent quick-hide .5; daemon; say agent quick .2; until_saw "quick .*online=1" 10 "back again"
say agent quit .6; saw agent "after shutdown capturing=0" "capture is off after shutdown"; saw agent "exit 0" "clean exit"
