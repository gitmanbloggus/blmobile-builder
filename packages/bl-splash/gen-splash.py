#!/usr/bin/env python3
# Generate the 320x480 P6 splash for BusyBox fbsplash as a deterministic
# gzip.  Run from this directory: python3 gen-splash.py
import gzip
import math
import sys

W, H = 320, 480
TOP = (8, 12, 24)
BOTTOM = (20, 32, 56)

img = bytearray()
for y in range(H):
    t = y / (H - 1)
    row = bytes((
        int(TOP[0] + (BOTTOM[0] - TOP[0]) * t),
        int(TOP[1] + (BOTTOM[1] - TOP[1]) * t),
        int(TOP[2] + (BOTTOM[2] - TOP[2]) * t),
    )) * W
    img += row


def px(x, y, c):
    if 0 <= x < W and 0 <= y < H:
        i = (y * W + x) * 3
        img[i:i + 3] = bytes(c)


def rect(x0, y0, x1, y1, c):
    for y in range(max(0, y0), min(H, y1)):
        for x in range(max(0, x0), min(W, x1)):
            px(x, y, c)


def ellipse(cx, cy, rx, ry, c):
    for y in range(cy - ry, cy + ry + 1):
        for x in range(cx - rx, cx + rx + 1):
            if ((x - cx) / rx) ** 2 + ((y - cy) / ry) ** 2 <= 1.0:
                px(x, y, c)


def line(x0, y0, x1, y1, c):
    n = max(abs(x1 - x0), abs(y1 - y0))
    for i in range(n + 1):
        t = i / n if n else 0
        px(round(x0 + (x1 - x0) * t), round(y0 + (y1 - y0) * t), c)


# a few dim stars, fixed positions so the output is reproducible
for x, y in ((32, 60), (270, 90), (45, 180), (285, 220), (24, 300),
             (295, 330), (60, 380), (255, 395)):
    px(x, y, (90, 100, 130))
    px(x + 1, y, (50, 58, 80))

# balloon: outline, body, highlight, basket, ropes
ellipse(160, 165, 61, 72, (110, 88, 60))
ellipse(160, 165, 57, 68, (235, 219, 188))
ellipse(140, 140, 17, 23, (250, 241, 218))
ellipse(181, 190, 8, 12, (218, 198, 164))

rect(144, 245, 176, 277, (120, 74, 40))
for y in range(252, 277, 8):
    rect(144, y, 176, y + 2, (158, 104, 58))
line(141, 230, 149, 247, (190, 170, 140))
line(179, 230, 171, 247, (190, 170, 140))

FONT = {
    'b': ('10000', '10000', '11100', '10010', '10010', '10010', '11100'),
    'l': ('01100', '00100', '00100', '00100', '00100', '00100', '01110'),
    'm': ('00000', '00000', '11010', '10101', '10101', '10101', '10101'),
    'o': ('00000', '00000', '01100', '10010', '10010', '10010', '01100'),
    'i': ('00100', '00000', '01100', '00100', '00100', '00100', '01110'),
    'e': ('00000', '00000', '01100', '10010', '11110', '10000', '01100'),
}


def text(s, x, y, scale, c):
    for ch in s:
        glyph = FONT[ch]
        for gy, row in enumerate(glyph):
            for gx, bit in enumerate(row):
                if bit == '1':
                    rect(x + gx * scale, y + gy * scale,
                         x + (gx + 1) * scale, y + (gy + 1) * scale, c)
        x += 6 * scale


label = 'blmobile'
scale = 3
width = len(label) * 6 * scale - scale
text(label, (W - width) // 2, 330, scale, (240, 240, 240))

ppm = b'P6\n%d %d\n255\n' % (W, H) + bytes(img)
out = gzip.compress(ppm, 9, mtime=0)
path = sys.argv[1] if len(sys.argv) > 1 else 'files/splash.ppm.gz'
with open(path, 'wb') as f:
    f.write(out)
print('%s: %d bytes raw PPM, %d bytes gzip' % (path, len(ppm), len(out)))
