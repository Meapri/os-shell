# Every panel for a human to look at
. /tmp/e2e/common.sh
notes() {
  notify-send -a Firefox -i firefox -A default=열기 "다운로드 완료" "uiui-linux-1.4.tar.zst을(를) 저장했어요." & sleep .2
  notify-send -a "Claude Code" -i kitty -A default=보기 "작업이 끝났어요" "메뉴 5개를 빌드하고 단위 테스트 130개를 통과했어요. 결과를 확인해 주세요." & sleep .2
  notify-send -a 캘린더 "디자인 리뷰" "오후 3:00 · 회의실 B" & sleep .3
}
say d "open start"; shot start-menu-$THEME 1
say d "open all"; shot start-all-$THEME
say d "open start" .3; inject type 'ter'; shot start-search-$THEME; say d "close start" .5
say d "open launcher"; shot launcher-empty-$THEME
inject type '<Hangul>gksrmf'; shot launcher-korean-$THEME; inject type '<Hangul>'; say d "close launcher" .5
say d "open launcher" .4; inject type '1280x1.5'; shot launcher-calc-$THEME; say d "close launcher" .5
say d "open control"; shot control-empty-$THEME; say d "close control" .5
notes; shot toasts-$THEME
say d "open session"; shot notifications-session-$THEME; say d "close session" .5
say d "inset 408" .3; say d "open control"; shot control-toasts-$THEME; say d "toasts off" .5; shot control-center-$THEME; say d "close control" .5
bye
