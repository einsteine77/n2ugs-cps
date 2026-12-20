# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 N2UGS
# The N2UGS startup image: 128 x 128, 16 colors at most (the color splash), and its 64 x 64 shade fallback
from PIL import Image, ImageDraw, ImageFont
S = 128
BLACK, PLATE, EDGE = (0, 0, 0), (0x27, 0x32, 0x3E), (0x3D, 0x4B, 0x5B)
AMBER, RED, WHITE, MUTED = (0xF0, 0xA0, 0x33), (0xE5, 0x53, 0x4B), (0xEE, 0xF2, 0xF6), (0x8A, 0x98, 0xA6)
mix = lambda a, b, t: tuple(round(a[i] * (1 - t) + b[i] * t) for i in range(3))
PALETTE = [BLACK, PLATE, EDGE, AMBER, RED, WHITE, MUTED,
           mix(PLATE, WHITE, .33), mix(PLATE, WHITE, .66), mix(PLATE, AMBER, .5), mix(PLATE, RED, .5),
           mix(PLATE, MUTED, .5), mix(BLACK, PLATE, .5), mix(BLACK, EDGE, .5)]

img = Image.new("RGB", (S, S), BLACK)
d = ImageDraw.Draw(img)
# the plate, as the N2UGS mark has it
d.rounded_rectangle((1, 1, S - 2, S - 2), radius=16, fill=PLATE, outline=EDGE, width=2)
# signal bars and the TX lamp
base, bw, gap = 64, 13, 8
x0 = (S - (3 * bw + 2 * gap)) // 2
for i, hgt in enumerate((18, 31, 45)):
    x = x0 + i * (bw + gap)
    d.rounded_rectangle((x, base - hgt, x + bw - 1, base), radius=2, fill=AMBER)
d.ellipse((x0 + 1, 19 - 5 + 4, x0 + 11, 29 + 4 - 5), fill=RED)
# the callsign, as large as fits
font = None
for size in range(40, 18, -1):
    f = ImageFont.truetype("/home/claude/boot/BarlowCondensed-Bold.ttf", size)
    l, t, r, b = d.textbbox((0, 0), "N2UGS", font=f)
    if r - l <= S - 26:
        font = f
        break
l, t, r, b = d.textbbox((0, 0), "N2UGS", font=font)
d.text(((S - (r - l)) // 2 - l, 72 - t), "N2UGS", font=font, fill=WHITE)
ty = 72 + (b - t)
# the tuning dial: 136 to 520 MHz, the transmit bands lit
dl, dr, dy = 16, S - 17, ty + 9
span = dr - dl
for k in range(0, 41):
    x = dl + round(k * span / 40)
    d.line((x, dy, x, dy + (5 if k % 5 == 0 else 2)), fill=MUTED)
pos = lambda f: dl + round((f - 136) / (520 - 136) * span)
for a, z in ((136, 174), (220, 230), (400, 480)):
    d.rectangle((pos(a), dy - 3, pos(z), dy - 2), fill=AMBER)

# every pixel to the nearest palette color: the radio's 16 entries hold it exactly
def near(c):
    return min(PALETTE, key=lambda p: sum((p[i] - c[i]) ** 2 for i in range(3)))
px = img.load()
for y in range(S):
    for x in range(S):
        px[x, y] = near(px[x, y])
img.save("n2ugs-boot-128.png")
print("colors:", len(set(img.getdata())), "dial y", dy, "font", font.size)
img.resize((64, 64), Image.LANCZOS).save("n2ugs-boot-64.png")
img.resize((S * 4, S * 4), Image.NEAREST).save("n2ugs-boot-preview-4x.png")
