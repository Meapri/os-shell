# The hardest backdrops: dark glass over a light picture, and light glass over a dark one
THEME=light; . /tmp/e2e/common.sh; say d dark .6
notify-send -t 60000 -a Firefox -i firefox "다운로드 완료" "uiui-linux-1.4.tar.zst을(를) 저장했어요." & 
say d "open start"; shot contrast-start 1; say d "close start" .5
say d "open control"; shot contrast-control 1; say d "close control" .5
say d "open session"; shot contrast-session 1; say d "close session" .5
# WCAG contrast of the muted ink against the bare card: ink, x, y
ratio() { /usr/bin/python3 -c "
import sys
def l(h): return sum(w * (c / 12.92 if c <= .04045 else ((c + .055) / 1.055) ** 2.4) for w, c in zip((.2126, .7152, .0722), (int(h[i:i+2], 16) / 255 for i in (0, 2, 4))))
a, b = sorted(map(l, sys.argv[1:]), reverse=True); print(round((a + .05) / (b + .05), 2))" "$1" "$(pixel $2 $3)"; }
enough() { local r=$(ratio $2 $3 $4); if (( $(echo "$r >= 3" | bc) )); then ok "$1: $r:1"; else bad "$1" "$r:1"; fi; }
say d "open control" 1; enough "muted ink on a dark toast" a1a1aa 1200 80; enough "primary ink there" fafafa 1200 80
enough "muted ink in the dark control center" a1a1aa 1120 768; enough "on a tile" a1a1aa 1240 560; enough "on the player" a1a1aa 1050 725; say d "close control" .5
say d "open start" .8; enough "muted ink in the dark start menu" a1a1aa 550 690; say d "close start" .5
/tmp/test_window dark D 000000 & sleep .5; say d light .6
say d "open control" 1; enough "muted ink on a light toast" 52525b 1200 80; enough "in the light control center" 52525b 1120 768; enough "on a tile" 52525b 1240 560; shot contrast-light 0; say d "close control" .5
say d "open start" .8; enough "in the light start menu" 52525b 550 690; say d "close start" .5
bye
