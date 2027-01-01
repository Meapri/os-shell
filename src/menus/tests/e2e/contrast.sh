# Toasts, the launcher and the session menu. The start menu and the control center have scenes of their own.
. /tmp/e2e/common.sh; . /tmp/e2e/contrast-lib.sh
for look in dark light; do
  hardest $look
  notify-send -t 60000 -a Firefox -i firefox "다운로드 완료" "uiui-linux-1.4.tar.zst을(를) 저장했어요." & sleep .9
  enough "$look: a toast" $S 1130 20
  say d "open launcher"; up launcher .2; typed launcher fi; shot contrast-launcher-$look 0
  enough "the launcher's field" $P 700 217; enough "the selected result and its detail" $S $(by 100 0 $(at row))
  enough "another result and its detail" $S $(by 100 0 $(at row 1))
  say d "close launcher" .5; say d "open session"; up session; shot contrast-session-$look 0
  enough "a row of the session menu" $P $(by 80 0 $(at choice))
  inject type 'r'; sleep .6; shot contrast-session-asks-$look 0; enough "a question" $S 760 312; enough "its answer" $K $(by 80 0 $(at choice 3)); enough "the way back" $P $(by 80 0 $(at choice 2))
  say d "close session" .5; kill $page; sleep .4
done
bye
