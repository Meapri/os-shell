"""steps.py BASE   two numbers about a recording of uiui-record: STEP FLICKER

STEP     how much of all that changed did so in the largest single frame, in percent. A cut has about half, a fade a
         tenth.
FLICKER  how far the picture went and came back within three frames, as a mean difference of brightness (0 to 255)
         over patches of 60 pixels. One picture may well leave before the next one comes, that is no flicker: it takes
         longer. Moving text averages out within a patch."""
import sys

PATCH = 60
base = sys.argv[1]
count, width, height, _ = map(int, open(base + ".txt").readline().split())
row = width * 4
frames, patches = [], []
with open(base + ".raw", "rb") as raw:
    for frame in range(count):
        seen, means = bytearray(), []
        for top in range(0, height - PATCH + 1, PATCH):
            lines = []
            for y in range(top + 2, top + PATCH, 6):
                raw.seek((frame * height + y) * row)
                lines.append(raw.read(row)[1::4])  # green
            seen += lines[0][::9] + lines[5][::9]
            for left in range(0, width - PATCH + 1, PATCH):
                means.append(sum(sum(line[left : left + PATCH : 2]) for line in lines) / (len(lines) * PATCH / 2))
        frames.append(seen)
        patches.append(means)


def distance(a, b):
    return sum(abs(p - q) for p, q in zip(patches[a], patches[b])) / len(patches[a])


steps = [sum(abs(p - q) for p, q in zip(a, b)) for a, b in zip(frames, frames[1:])]
flicker = max(
    (
        (distance(i - a, i) + distance(i, i + b) - distance(i - a, i + b)) / 2
        for i in range(1, count - 1)
        for a in range(1, min(3, i) + 1)
        for b in range(1, min(3, count - 1 - i) + 1)
    ),
    default=0,
)
print(round(100 * max(steps, default=0) / max(sum(steps), 1)), round(flicker, 1))
