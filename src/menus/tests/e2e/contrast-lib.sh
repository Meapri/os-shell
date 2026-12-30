# WCAG contrast of an ink, RRGGBBAA, over the bare glass or fill beside the text: INK X Y
ratio() { /usr/bin/python3 -c "
import sys
ink, under = ([int(h[i:i+2], 16) / 255 for i in range(0, len(h), 2)] for h in sys.argv[1:])
drawn = [ink[3] * a + (1 - ink[3]) * b for a, b in zip(ink, under)]
def l(rgb): return sum(w * (c / 12.92 if c <= .04045 else ((c + .055) / 1.055) ** 2.4) for w, c in zip((.2126, .7152, .0722), rgb))
a, b = sorted((l(drawn), l(under)), reverse=True); print(round((a + .05) / (b + .05), 2))" "$1" "$(pixel $2 $3)"; }
enough() { local r=$(ratio $2 $3 $4); if (( $(echo "$r >= ${LEAST:-4.5}" | bc) )); then ok "$1: $r:1"; else bad "$1" "$r:1 on $(pixel $3 $4)"; fi; }
# A gray page behind everything. The glass turns light or dark with it, whatever the theme is.
hardest() { # dark | light   sets PAGE and the inks: P for text, S for the second line, K on the solid button
    if [ $1 = dark ]; then PAGE=${DARK_PAGE:-606060} P=ffffffff S=ffffffdb K=121212ff; else PAGE=${LIGHT_PAGE:-707070} P=000000b3 S=000000b3 K=f5f5f5ff; fi
    /tmp/test_window page$1 P $PAGE & page=$!; sleep .5; say d $1 .6
}
