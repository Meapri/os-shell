echo "The whole desktop"
export FAKE_ENGINE_PACE=.01; agentd; python3 -I /tmp/menus-e2e/fake_services.py player 2> $O/player.log &
shell; tray dropbox Dropbox; tray telegram Telegram
window org.gnome.TextEditor "회의 메모" light; put org.gnome.TextEditor 640 60 580 430; window kitty "프로젝트 셸"; put kitty 90 130 660 420
ticker build "빌드 로그"; to_space build 91; hyprctl dispatch "hl.dsp.focus({ window = \"address:$(address kitty)\" })" > /dev/null
ask "길게 설명해 줘"; sleep 2; ask "실패하는 작업"; ask "기다려 줘"; inject move 1270 420
glassy() { is "$1: glass by the compositor" "$(for s in bar $2; do glass $s; done | sort -u)" active; }
do_ toggleStartMenu; sleep 1.2; glassy "start menu" startMenu; shot desktop-light-bar-start; do_ toggleStartMenu
theme dark; do_ toggleControlCenter; sleep .5; notify-send -a 메시지 -i telegram "회의가 10분 뒤에 시작해요" "3층 회의실에서 만나요. 발표 자료도 가져와 주세요."; sleep 1.1
glassy "control center and toast" "controlCenter notifications"; shot desktop-dark-bar-cc; do_ toggleControlCenter; sleep 5
do_ toggleAgentHub; sleep 1; AFTER=1.2 inject move 330 311 click; is "Space 91 is live in the hub" "$(st .previewSpace)" 91; shot desktop-dark-agent-hub; do_ toggleAgentHub; sleep .5
do_ openOverview all; sleep 1.3; glassy overview overview; shot desktop-dark-overview; do_ openOverview all; sleep .4
clean
