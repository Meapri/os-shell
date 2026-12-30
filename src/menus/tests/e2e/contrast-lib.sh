# WCAG contrast of an ink against the bare glass or plate beside the text: INK X Y
ratio() { /usr/bin/python3 -c "
import sys
def l(h): return sum(w * (c / 12.92 if c <= .04045 else ((c + .055) / 1.055) ** 2.4) for w, c in zip((.2126, .7152, .0722), (int(h[i:i+2], 16) / 255 for i in (0, 2, 4))))
a, b = sorted(map(l, sys.argv[1:]), reverse=True); print(round((a + .05) / (b + .05), 2))" "$1" "$(pixel $2 $3)"; }
enough() { local r=$(ratio $2 $3 $4); if (( $(echo "$r >= ${LEAST:-4.5}" | bc) )); then ok "$1: $r:1"; else bad "$1" "$r:1"; fi; }
# The hardest backdrops. The glass turns light or dark with what is behind it, somewhere between 606060 and 707070,
# whatever the theme is: nothing brighter lies behind dark glass, and nothing darker behind light glass.
hardest() { # dark | light   sets PAGE and the inks PRIMARY SECONDARY MUTED and that of words on cobalt/coral
    if [ $1 = dark ]; then PAGE=606060 P=ffffff S=edf3ff M=dbe5f8 C=e8f2ff R=ffe6ec; else PAGE=707070 P=0a0f1c S=1e2638 M=283146 C=0d287a R=63041c; fi
    /tmp/test_window page$1 P $PAGE & page=$!; sleep .5; say d $1 .6
}
