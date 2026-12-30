echo "How it looks, in THEME: both panels at rest, and the glass they stand on"
# The glass follows what is behind it, so a light look needs a bright WALLPAPER.
T=${LOOK:-dark}
rm -f $O/engine.log; /tmp/hanul-ime 2> $O/ime.log & daemon; backdrop
start agent os-shell-agent-harness; sleep .6; theme $T; inject move 20 20
say agent quick 1; until_saw "quick visible=1" 8 "open"; for _ in $(seq 40); do [ "$(lumen active_cards)" = 1 ] && break; sleep .1; done; is "Quick Agent is one sheet" 1 "$(lumen active_cards)"; shot neon-quick-rest-$T
inject move 892 206 click; inject move 20 20; sleep .5; shot neon-quick-options-$T; inject type '<Esc>'; sleep .3; snap; saw agent "quick visible=1" "Escape puts the options away first"
inject type '<Hangul>rlfrp tjfaudgo wnj'; shot neon-quick-draft-$T; inject type '<Enter>'; n=; for _ in $(seq 25); do n="$n$(lumen active_cards)"; sleep .02; done; is "it keeps its glass while the answer unrolls" 1 "$(echo $n | fold -w1 | sort -u | tr -d '\n')"; until_saw "quick .*bytes=[1-9][0-9][0-9]" 8 "it answers"; shot neon-quick-streaming-$T
until_saw "quick .*activity=\[완료 · 도구 3회" 12 "to the end"; inject move 640 420 wheel -30; inject move 20 20; sleep 1.2; shot neon-agent-quick-$T
say agent "ask 화면을 정리해 줘" .3; say agent "ask 실패하는 작업" .3; say agent "ask 기다려 줘" .6; say agent quick-hide .5
/tmp/test-window > $O/window.log 2>&1 & mapped uiui-kitgallery; to_space uiui-kitgallery 91
say agent hub 1.5; is "Agent Hub is one" 1 "$(lumen active_cards)"; shot hub-running-$T
inject move 220 $(row 3) click; inject move 20 20; sleep 1.5; shot neon-agent-hub-$T
inject move 585 152 click; inject move 20 20; sleep .5; shot neon-agent-hub-tools-$T; inject move 585 152 click
inject move 220 $(row 1) click; inject move 20 20; sleep .8; shot hub-error-$T
is "no GL errors" 0 "$(lumen gl_errors)"; is "nothing refused" 0 "$(lumen rejected)"; is "no plates" 0 "$(lumen plates)"; is "every fill worked" 0 "$(lumen fill_failures)"
say agent quit .5; saw agent "exit 0" "clean exit"
