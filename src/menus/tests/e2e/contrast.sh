# Toasts, the launcher and the session menu. The start menu and the control center have scenes of their own.
. /tmp/e2e/common.sh; . /tmp/e2e/contrast-lib.sh
for look in dark light; do
  hardest $look
  notify-send -t 60000 -a Firefox -i firefox "다운로드 완료" "uiui-linux-1.4.tar.zst을(를) 저장했어요." & sleep .9
  enough "$look: a toast's title" $P 1130 30; enough "its text" $S 1240 48; enough "its app" $M 1130 30
  say d "open launcher"; up launcher .2; typed launcher fi; shot contrast-launcher-$look 0
  enough "the launcher's field" $P 700 202; enough "the selected result" $P 700 258; enough "its detail" $S 700 258
  enough "a result" $P 700 302; enough "its detail" $S 700 302; enough "its note" $C 700 302
  say d "close launcher" .5; say d "open session"; up session; shot contrast-session-$look 0
  enough "the session's selected row" $P $(by 80 0 $(at choice)); enough "another" $P $(by 80 0 $(at choice 1))
  inject move $(at choice 4); sleep .5; shot contrast-session-off-$look 0; enough "power off" $R $(by 80 0 $(at choice 4))
  inject type 'r'; sleep .6; enough "a question" $R $(by 100 -14 $(at choice 3))
  say d "close session" .5; kill $page; sleep .4
done
bye
