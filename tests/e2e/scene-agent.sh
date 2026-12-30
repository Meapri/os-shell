echo "Quick Agent and Agent Hub with a live picture of Space 91"
export FAKE_ENGINE_PACE=.02; agentd; shell; window work "작업 창"; put work 160 90 760 460
ask "길게 설명해 줘"; ask "기다려 줘"; yes_ "the bar counts running agents" '[ "$(st .surfaces.bar.frames)" -gt 0 ]'
ticker build "빌드 로그"; to_space build 91; is "a window works on Space 91" "$(where build)" 91
is "nothing is captured yet" "$(st .previewSpace)" 0
do_ toggleQuickAgent; sleep .7; is "Quick Agent" "$(open_)" quickAgent; inject type '<Hangul>ghkaus tjfaud<Enter>'; yes_ "answers" 'grep -q "화면 설명" $O/engine.log' 'tail -c 300 $O/engine.log'; sleep .8; shot quick
do_ toggleAgentHub; sleep 1; is "the hub instead" "$(open_)" agentHub
is "shows Space 91" "$(st .previewSpace)" 91; a=$(st .previewFrames); sleep 1; b=$(st .previewFrames); expect "live ($a, then $b frames)" $((b > a + 3)); shot hub
theme dark; shot hub-dark
do_ toggleAgentHub; sleep .5; is "closed: no capture" "$(open_)$(st .previewSpace)" 0
rest "with a busy window on Space 91" 3
do_ openOverview all; sleep .9; shot overview; is "overview" "$(open_) $(glass overview)" "overview active"; do_ openOverview all; sleep .4; is "again closes it" "$(open_)" ""
clean
