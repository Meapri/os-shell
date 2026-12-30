"""Fills a terminal with text and color, for something to see through the glass."""
import os
import sys
import time

time.sleep(0.4)
columns, rows = os.get_terminal_size()
words = "빠른 갈색 여우가 게으른 개를 뛰어넘어요 The quick brown fox jumps over the lazy dog 0123456789".split()
bars = ["239;68;68", "249;115;22", "234;179;8", "34;197;94", "6;182;212", "59;130;246", "168;85;247", "236;72;153"]
lines = []
for row in range(rows):
    if row % 6 == 4:
        lines.append("".join(f"\x1b[48;2;{bars[(i + row) % 8]}m      " for i in range(columns // 6)) + "\x1b[0m")
        continue
    line, i = "", row * 3
    while len(line) < columns * 0.6:
        line += words[i % len(words)] + " "
        i += 1
    lines.append(line)
sys.stdout.write("\x1b[?25l\x1b[?7l\x1b[2J\x1b[H" + "\r\n".join(lines))
sys.stdout.flush()
time.sleep(9999)
