echo "How it looks: both panels in every state, on the glass they stand on"
# The glass follows what is behind it, so a light look needs a bright WALLPAPER and a dark one a dark.
T=${LOOK:-dark}
/tmp/hanul-ime 2> $O/ime.log & daemon; backdrop
DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent kitty --config NONE --class kitty -o background='#f2f2f2' -o foreground='#1c1c1c' -o cursor_blink_interval=0 -o update_check_interval=0 \
    sh -c 'printf "error: mutex in namespace std does\nnot name a type\n  41 | std::mutex lock_;\nninja: build stopped: subcommand failed.\n"; sleep 600' > $O/term.log 2>&1 & mapped kitty
k=address:$(address kitty); for d in "float({ action = \"enable\", window = \"$k\" })" "resize({ x = 520, y = 182, window = \"$k\" })" "move({ x = 714, y = 32, window = \"$k\" })"; do hyprctl dispatch "hl.dsp.window.$d" > /dev/null; done
start agent os-shell-agent-harness; sleep .6; theme $T; inject move 20 20
say agent quick 1; until_saw "quick visible=1 .*online=1" 8 "open"; for _ in $(seq 40); do [ "$(lumen active_cards)" = 1 ] && break; sleep .1; done
is "Quick Agent is one sheet" 1 "$(lumen active_cards)"; shot quick-idle-$T
inject move $PLUS click; inject move 20 21; sleep .6; shot quick-options-$T; inject type '<Esc>'; sleep .3; snap; saw agent "quick visible=1" "Escape puts the options away first"
inject type '<Hangul>rlfrp tjfaudgo wnj'; shot quick-draft-$T; inject type '<Enter>'
n=; for _ in $(seq 25); do n="$n$(lumen active_cards)"; sleep .02; done; is "it keeps its glass while the answer unrolls" 1 "$(echo $n | fold -w1 | sort -u | tr -d '\n')"
until_saw "quick .*bytes=[1-9][0-9][0-9]" 8 "it answers"; shot quick-streaming-$T; until_saw "quick .*activity=\[완료 · 도구 3회" 12 "to the end"; sleep .6; shot quick-long-$T
inject move 1046 226 click; sleep .3; say agent "quick 빌드가 왜 실패했어?"; inject type '<Enter>'; until_saw "quick .*activity=\[완료 · 도구 2회" 8 "the question of the design"; inject move 20 20; sleep .8; shot quick-answer-$T
inject move $FIELD click type 'rlekfu<Enter>'; until_saw "quick .*activity=\[실행 중 · Bash" 5 "a task that keeps running"; sleep .3; shot quick-running-$T; inject move $SEND click; until_saw "quick .*activity=\[취소" 4 "stopped"; sleep .4; shot quick-stopped-$T
say agent "ask 실패하는 작업" .3; say agent "ask 기다려 줘" .6; say agent quick-hide .5
say agent hub 1.2; is "Agent Hub is one" 1 "$(lumen active_cards)"; shot hub-running-$T
inject move 230 $(row 3) click; inject move 20 20; sleep .8; shot hub-answer-$T
/tmp/test-window > $O/window.log 2>&1 & mapped uiui-kitgallery; to_space uiui-kitgallery 91; ticker; sleep 1; snap; saw agent "preview=91" "a space beside it"; shot hub-space-$T
inject move 790 233 click; inject move 20 20; sleep .6; shot hub-tools-$T; is "still one" 1 "$(lumen active_cards)"
inject move 230 $(row 1) click; inject move 20 20; sleep .8; shot hub-error-$T
glass_clean; say agent quit .5; saw agent "exit 0" "clean exit"
