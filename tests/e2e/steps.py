"""steps.py BASE   how much of all that changed in a recording of uiui-record changed in its largest single frame, in
percent. A cut has about half, a fade a tenth."""
import sys

base = sys.argv[1]
count, width, height, _ = map(int, open(base + ".txt").readline().split())
row = width * 4
frames = []
with open(base + ".raw", "rb") as raw:
    for frame in range(count):
        seen = bytearray()
        for y in range(4, height, 24):
            raw.seek((frame * height + y) * row)
            seen += raw.read(row)[1::36]  # green, every ninth pixel
        frames.append(seen)
steps = [sum(abs(p - q) for p, q in zip(a, b)) for a, b in zip(frames, frames[1:])]
print(round(100 * max(steps, default=0) / max(sum(steps), 1)))
