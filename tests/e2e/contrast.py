"""contrast.py PNG dark|light X Y W H   WCAG contrast of the text in a box of pixels, dark or light ink.

The box frames one line of text closely. Its edge has no text on it: the worst pixel there is what the text has to
stand out from. The ink is what was really drawn, the most extreme hundredth of the box."""
import struct
import sys
import zlib


def png(path):
    data, at, body = open(path, "rb").read(), 8, b""
    while at < len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8])
        chunk = data[at + 8:at + 8 + n]
        at += 12 + n
        if kind == b"IHDR":
            w, h, depth, color = struct.unpack(">IIBB", chunk[:10])
        elif kind == b"IDAT":
            body += chunk
    assert depth == 8 and color in (2, 6)
    bpp, raw = {2: 3, 6: 4}[color], zlib.decompress(body)
    stride, rows, last = w * bpp, [], bytearray(w * bpp)
    for y in range(Y1 + 1):  # nothing below the box is needed
        start = y * (stride + 1)
        f, row = raw[start], bytearray(raw[start + 1:start + 1 + stride])
        for i in range(stride if f else 0):
            a, b, c = row[i - bpp] if i >= bpp else 0, last[i], last[i - bpp] if i >= bpp else 0
            if f == 1: p = a
            elif f == 2: p = b
            elif f == 3: p = (a + b) // 2
            else:
                e = a + b - c
                pa, pb, pc = abs(e - a), abs(e - b), abs(e - c)
                p = a if pa <= pb and pa <= pc else b if pb <= pc else c
            row[i] = (row[i] + p) & 255
        rows.append(row)
        last = row
    return bpp, rows


def luminance(pixel):
    channel = lambda v: v / 12.92 if v <= .04045 else ((v + .055) / 1.055) ** 2.4
    return sum(k * channel(v / 255) for k, v in zip((.2126, .7152, .0722), pixel))


path, ink = sys.argv[1:3]
X0, Y0, width, height = map(int, sys.argv[3:7])
X1, Y1 = X0 + width - 1, Y0 + height - 1
bpp, rows = png(path)
at = lambda x, y: luminance(rows[y][x * bpp:x * bpp + 3])
inside = sorted(at(x, y) for y in range(Y0, Y1 + 1) for x in range(X0, X1 + 1))
edge = [at(x, y) for x in range(X0, X1 + 1) for y in (Y0, Y1)] + [at(x, y) for y in range(Y0, Y1 + 1) for x in (X0, X1)]
drawn = inside[len(inside) // 100] if ink == "dark" else inside[-1 - len(inside) // 100]
worst = min(edge) if ink == "dark" else max(edge)
print(f"{(worst + .05) / (drawn + .05) if ink == 'dark' else (drawn + .05) / (worst + .05):.2f}")
