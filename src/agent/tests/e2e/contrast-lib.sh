# Sourced by the contrast scenes: a page of any gray behind the panels, and the contrast of every line on them.
T=${LOOK:-dark} # the glass goes by the page behind it, whatever this is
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
    for c in 000000 404040 808080 b0b0b0 ffffff; do # the glass takes its time from white to black
        echo "#$c" >&$page; sleep $([ $c = 000000 ] && echo 2.5 || echo 1.2); grim -s 1.5 -t ppm /tmp/page.ppm; python3 -I /tmp/reads.py "$@" > /tmp/reads 2>> $O/low-$T.txt
        read -r good text < /tmp/reads; expect "$what over #$c: $text" $good; cp /tmp/page.ppm $O/contrast-${what// /-}-$c-$T.ppm
    done
}
