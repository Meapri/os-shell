# The control center for a human to look at: at rest, each of its pages, and with notifications
. /tmp/e2e/common.sh
. /tmp/e2e/control-places.sh
notes() {
  notify-send -a Firefox -i firefox "다운로드 완료" "uiui-linux-1.4.tar.zst을(를) 저장했어요." & sleep .2
  notify-send -a "Claude Code" -i kitty "작업이 끝났어요" "메뉴 5개를 빌드하고 단위 테스트를 통과했어요. 결과를 확인해 주세요." & sleep .2
  notify-send -a 캘린더 "디자인 리뷰" "오후 3:00 · 회의실 B" & sleep .3
}
say d "toasts off"
say d "open control" .8; cards 1 "the card is the compositor's glass"; shot cc-empty-$THEME 0
for page in wifi bluetooth output inbox; do inject move $(control_at $page) click move 300 300; shot cc-$page-$THEME .8; inject type '<Esc>'; sleep .6; done
notes; sleep .3; shot cc-$THEME .5; inject move $(control_at inbox) click move 300 300; shot cc-notes-$THEME .8
/tmp/bin/uiui-inject move $(control_at note 1 3) sleep 40 move $(by 3 2 $(control_at note 1 3)) sleep 900 & sleep .5; shot cc-hover-$THEME .1; wait $!
say d "close control" .5
bye
