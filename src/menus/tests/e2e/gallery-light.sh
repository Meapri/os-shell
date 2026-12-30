# Every panel for a human to look at
. /tmp/e2e/common.sh
/tmp/test_window firefox "UiUi — GitHub" 24292f & sleep .3; /tmp/test_window org.kde.dolphin "문서" f4f4f6 & sleep .3; /tmp/test_window kitty "프로젝트 셸" 20242c & sleep .4
hyprctl dispatch 'hl.dsp.focus({ workspace = "2" })' > /dev/null; sleep .5; inject move 300 5
say d "toasts off"
say d "open control" 1.2; say d "close control" .5 # its first look takes a moment
notify-send -a Firefox -i firefox "다운로드 완료" "uiui-linux-1.4.tar.zst을(를) 저장했어요."
notify-send -a "Claude Code" -i kitty "작업이 끝났어요" "메뉴 5개를 빌드하고 단위 테스트를 통과했어요. 결과를 확인해 주세요."
notify-send -u critical -a 배터리 "충전기를 연결하세요" "배터리가 10% 남았어요."
say d "open control"; shot deck-$THEME 1
for page in wifi inbox; do inject move $(at $page) click move 300 300; shot deck-$page-$THEME .8; inject type '<Esc>'; sleep .5; done
say d "close control" .4
say d "open start"; shot canvas-$THEME .9
inject hold 15 20; shot canvas-all-$THEME .7
inject type 'fi'; shot canvas-search-$THEME .7
inject type 'xq'; shot canvas-nothing-$THEME .7; say d "close start" .4
say d "open launcher" .5; shot palette-empty-$THEME .2; inject type 'te'; shot palette-$THEME .6; say d "close launcher" .4
say d "open launcher" .4; inject type '1280x1.5'; shot palette-calc-$THEME .6; say d "close launcher" .4
say d "open session"; shot power-$THEME .8
# The critical one from before never went away by itself
say d "toasts on" .3
notify-send -t 60000 -a Firefox -i firefox "다운로드 완료" "uiui-linux-1.4.tar.zst을(를) 저장했어요."; sleep .3
notify-send -t 60000 -a "Claude Code" -i kitty "작업이 끝났어요" "메뉴 5개를 빌드하고 단위 테스트를 모두 통과했어요. 결과를 확인해 주세요."; sleep .3
inject move $(at choice 4)
shot power-toasts-$THEME 1; inject type 'r'; shot power-asks-$THEME .4; say d "close session" .4
bye
