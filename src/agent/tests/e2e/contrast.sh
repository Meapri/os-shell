echo "Every line of text as it is drawn, against what it stands on, from a black page behind the glass to a white one"
T=${LOOK:-dark}
/tmp/hanul-ime 2> $O/ime.log & daemon
mkfifo /tmp/page; exec {page}<>/tmp/page
DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent kitty -o background='#000000' -o cursor_blink_interval=0 -o update_check_interval=0 \
    --class page sh -c 'printf "\033[?25l"; while read -r c; do printf "\033]11;%s\033\\" "$c"; done < /tmp/page' > $O/kitty.log 2>&1 & sleep 1.5
start agent os-shell-agent-harness; sleep .6; theme $T; inject move 20 20
cat > /tmp/reads.py <<'P'
# The most frequent color of each box is what the text stands on; the ink is the pixel that differs most from it.
# Anti-aliasing only makes that less than the ink really is.
import collections, sys
data = open("/tmp/page.ppm", "rb").read(); _, size, _, pixels = data.split(b"\n", 3); w, h = map(int, size.split()); scale = w / 1280
def lum(c): return sum(k * (v / 12.92 if v <= .04045 else ((v + .055) / 1.055) ** 2.4) for k, v in zip((.2126, .7152, .0722), (v / 255 for v in c)))
def ratio(a, b): a, b = sorted((lum(a), lum(b)), reverse=True); return (a + .05) / (b + .05)
worst = None
for box in sys.argv[1:]:
    label, *r = box.rsplit(" ", 4); x, y, bw, bh = (int(int(v) * scale) for v in r)
    colors = collections.Counter(tuple(pixels[(row * w + col) * 3:(row * w + col) * 3 + 3]) for row in range(y, y + bh) for col in range(x, x + bw))
    ground = colors.most_common(1)[0][0]; best = max(ratio(c, ground) for c in colors)
    if worst is None or best < worst[0]: worst = (best, label, "%02x%02x%02x" % ground)
    if best < 4.5: print("low", label, round(best, 2), "on %02x%02x%02x" % ground, file=sys.stderr)
print(int(worst[0] >= 4.5), f"at least {worst[0]:.1f}:1 ({worst[1]}, on #{worst[2]})")
P
sweep() { # WHAT BOX...   a box is "LABEL X Y W H" in points
    local what=$1 c good text; shift
    for c in 000000 404040 808080 b0b0b0 ffffff; do
        echo "#$c" >&$page; sleep 1.2; grim -s 1.5 -t ppm /tmp/page.ppm; python3 -I /tmp/reads.py "$@" > /tmp/reads 2>> $O/low-$T.txt
        read -r good text < /tmp/reads; expect "$what over #$c: $text" $good; cp /tmp/page.ppm $O/contrast-${what// /-}-$c-$T.ppm
    done
}
say agent quick 1; until_saw "quick visible=1" 8 "Quick Agent"; sleep .6
sweep line "placeholder 348 143 160 22" "window pill 345 196 40 20" "selection pill 415 196 50 20" "engine 858 196 74 20"
inject move 892 206 click; inject move 20 20; sleep .5
sweep options "label 348 200 60 20" "chosen 447 200 40 20" "context 597 200 44 20" "engine 513 240 40 20" "lane 499 280 34 20" "done 908 324 26 20"
inject type '<Hangul>rlfrp tjfaudgo wnj<Enter>'; until_saw "quick .*activity=\[완료 · 도구 3회" 14 "an answer"; sleep .5
sweep conversation "question 830 202 88 20" "heading 348 245 86 20" "answer 348 276 110 20" "code 362 396 136 20" "marker 348 504 12 20" "status 352 600 28 20" "action 402 600 28 20" "way to the hub 460 600 90 20" "engine 858 600 74 20"
say agent "ask 실패하는 작업" .6; say agent quick-hide .5; say agent hub 1.2; inject move 20 20
one=$(pixel 280 $(row 0)); two=$(pixel 280 $(row 1)); expect "the shown task is marked in the list (#$one, not #$two)" $(( 16#$one != 16#$two ))
sweep hub "title 120 106 58 22" "new task 296 106 40 20" "chosen task 122 152 80 18" "its detail 136 176 58 16" "engine chip 286 175 40 18" "task 122 216 80 18" "detail 136 240 44 16" "question 376 108 110 24" "status badge 392 142 50 20" "error 400 186 130 22" "placeholder 372 667 110 20"
say agent quit .5; saw agent "exit 0" "clean exit"
