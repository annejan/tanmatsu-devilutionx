# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# Usage: python3 tools/mkicon.py metadata
# Draws the app icon: a dungeon door in a stone wall with fire behind it.
# Original art.
import sys
from PIL import Image, ImageDraw

S = 512
out = sys.argv[1]

img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)
# stone wall
d.rounded_rectangle((8, 8, S - 8, S - 8), radius=96, fill=(46, 40, 38, 255))
for row in range(7):
    y = 40 + row * 64
    off = 0 if row % 2 == 0 else 48
    for col in range(-1, 6):
        x = off + col * 96 + 24
        d.rounded_rectangle((x, y, x + 88, y + 56), radius=8, fill=(70, 62, 58, 255))
d.rounded_rectangle((8, 8, S - 8, S - 8), radius=96, outline=(20, 16, 14, 255), width=14)
# the door: an arch, dark, with fire light inside
d.rectangle((150, 230, S - 150, S - 40), fill=(18, 8, 6, 255))
d.pieslice((150, 120, S - 150, 340), 180, 360, fill=(18, 8, 6, 255))
# flames
for (cx, h, w, col) in [
    (256, 230, 90, (200, 40, 16, 255)),
    (210, 160, 56, (230, 90, 20, 255)),
    (300, 180, 60, (230, 90, 20, 255)),
    (256, 140, 46, (250, 190, 60, 255)),
]:
    base = S - 50
    d.polygon([(cx - w, base), (cx, base - h), (cx + w, base)], fill=col)
# arch stones
d.arc((140, 110, S - 140, 350), 180, 360, fill=(120, 108, 100, 255), width=22)
d.line((150, 230, 150, S - 40), fill=(120, 108, 100, 255), width=22)
d.line((S - 150, 230, S - 150, S - 40), fill=(120, 108, 100, 255), width=22)

for n in (16, 32, 64):
    img.resize((n, n), Image.LANCZOS).save(f"{out}/icon{n}.png")
