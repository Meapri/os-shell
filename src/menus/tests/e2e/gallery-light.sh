# Every panel for a human to look at
. /tmp/e2e/common.sh
/tmp/test_window firefox "UiUi — GitHub" 24292f & sleep .3; /tmp/test_window org.kde.dolphin "문서" f4f4f6 & sleep .3; /tmp/test_window kitty "프로젝트 셸" 20242c & sleep .4
hyprctl dispatch 'hl.dsp.focus({ workspace = "2" })' > /dev/null; sleep .5; inject move 700 5
say d "toasts off"
say d "open start"; shot start-$THEME .9; cards 1 "Start is one sheet of the compositor's glass"
say d "close start" .4
say d "open control"; shot control-$THEME .9; cards 1 "Control Center too"; say d "close control" .5
say d "open launcher" .5; inject type 'te'; shot launcher-$THEME .6; cards 1 "the launcher too"; say d "close launcher" .4
say d "open session"; shot session-$THEME .8; cards 1 "the session menu too"; inject type 'r'; shot session-asks-$THEME .4; say d "close session" .4
say d "toasts on" .3
notify-send -t 60000 -a Firefox -i firefox "다운로드 완료" "uiui-linux-1.4.tar.zst을(를) 저장했어요."; sleep .3
notify-send -t 60000 -a "Claude Code" -i kitty "작업이 끝났어요" "메뉴 5개를 빌드하고 단위 테스트를 모두 통과했어요. 결과를 확인해 주세요."; sleep .3
shot toasts-$THEME 1; cards 2 "a sheet for each toast"
bye
