# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 N2UGS
# The N2UGS startup image with tropical palms behind the mark: 128 x 128, 16 colors at most.
# Takes the stock n2ugs-boot-128.png (from make_boot.py) and paints a palm-and-sea scene into the plate only,
# keeping a 1-pixel plate halo around the bars and callsign; the dial sits straight on the sea. The sun takes the
# red TX lamp's place above the first bar.
#   python3 make_boot_palms.py [n2ugs-boot-128.png]   then   python3 splash_c.py n2ugs-boot-palms-128.png n2ugs_splash.h
import math, sys
from PIL import Image, ImageDraw, ImageFilter

S, K = 128, 4                      # final edge, supersample factor
src = sys.argv[1] if len(sys.argv) > 1 else "n2ugs-boot-128.png"
base = Image.open(src).convert("RGB")
PLATE = (0x27, 0x32, 0x3E)
# take out the red TX lamp: the sun goes there
_bp = base.load()
for _y in range(12, 36):
    for _x in range(30, 54):
        _bp[_x, _y] = PLATE

# scene colors (added to the stock 10, still 16 or fewer)
SKY_HI   = PLATE
SUN      = (0xB8, 0x5E, 0x4A)      # low coral sun, kept dim so the amber bars stay the brightest thing
SUN_GLOW = (0x4A, 0x3E, 0x48)
PALM     = (0x12, 0x19, 0x20)      # silhouettes, darker than the plate
PALM_HI  = (0x1C, 0x3A, 0x36)      # green edge light on the fronds
SEA      = (0x1D, 0x4A, 0x55)
SCENE = [SKY_HI, SUN, SUN_GLOW, PALM, PALM_HI, SEA]

W = S * K
bg = Image.new("RGB", (W, W), SKY_HI)
d = ImageDraw.Draw(bg)
P = lambda x, y: (x * K, y * K)

# sun, in place of the red TX lamp above the first bar, with a glow ring
sx, sy, sr = 42, 23, 10
d.ellipse((*P(sx - sr - 5, sy - sr - 5), *P(sx + sr + 5, sy + sr + 5)), fill=SUN_GLOW)
d.ellipse((*P(sx - sr, sy - sr), *P(sx + sr, sy + sr)), fill=SUN)
# sea from the horizon down
hz = 112
d.rectangle((*P(0, hz), *P(S, S)), fill=SEA)
# the sun's reflection, straight down under it and narrowing toward the viewer, plus a few plain swells
for y, x0, x1, c in ((116, sx - 13, sx + 13, SUN), (119, sx - 9, sx + 9, SUN), (122, sx - 6, sx + 6, SUN), (125, sx - 3, sx + 3, SUN),
                     (118, 78, 92, SKY_HI), (123, 96, 110, SKY_HI)):
    d.line((*P(x0, y), *P(x1, y)), fill=c, width=K)

def bez(p0, p1, p2, t):
    return tuple((1 - t) ** 2 * p0[i] + 2 * (1 - t) * t * p1[i] + t * t * p2[i] for i in range(2))

def trunk(b, c, top, w0, w1):
    n = 40
    for k in range(n):
        t0, t1 = k / n, (k + 1) / n
        a, z = bez(b, c, top, t0), bez(b, c, top, t1)
        w = w0 + (w1 - w0) * t0
        d.line((*P(*a), *P(*z)), fill=PALM, width=round(w * K))
        if k % 3 == 0:  # the trunk's rings
            nx, ny = z[0] - a[0], z[1] - a[1]
            L = math.hypot(nx, ny) or 1
            px, py = -ny / L * w / 2, nx / L * w / 2
            d.line((*P(a[0] - px, a[1] - py), *P(a[0] + px, a[1] + py)), fill=PALM_HI, width=max(1, K // 2))

def frond(c, ang, length, droop, width):
    # a leaf along a drooping curve, serrated into leaflets
    a = math.radians(ang)
    tip = (c[0] + math.cos(a) * length, c[1] - math.sin(a) * length + droop)
    mid = (c[0] + math.cos(a) * length * .55, c[1] - math.sin(a) * length * .55 - droop * .35)
    n = 14
    top, bot = [], []
    for k in range(n + 1):
        t = k / n
        p = bez(c, mid, tip, t)
        q = bez(c, mid, tip, min(1, t + .01))
        nx, ny = q[0] - p[0], q[1] - p[1]
        L = math.hypot(nx, ny) or 1
        nx, ny = -ny / L, nx / L
        w = width * math.sin(math.pi * min(1, t * 1.15)) * (1.6 if k % 2 else .7)
        top.append(P(p[0] + nx * w, p[1] + ny * w))
        bot.append(P(p[0] - nx * w * .6, p[1] - ny * w * .6))
    d.polygon(top + bot[::-1], fill=PALM)
    pts = [P(*bez(c, mid, tip, k / n)) for k in range(n + 1)]
    d.line(pts, fill=PALM_HI, width=max(1, K // 2))

def palm(b, c, crown, w0, w1, fronds):
    trunk(b, c, crown, w0, w1)
    for ang, length, droop, width in fronds:
        frond(crown, ang, length, droop, width)
    d.ellipse((*P(crown[0] - 3, crown[1] - 3), *P(crown[0] + 3, crown[1] + 3)), fill=PALM)

# tall palm leaning in from the left corner, shorter one on the right
palm((4, 130), (2, 70), (20, 24), 7, 3.5,
     [(165, 22, 10, 3.2), (135, 20, 4, 3), (95, 16, -2, 2.6), (60, 22, 6, 3), (25, 26, 14, 3.2), (-10, 22, 16, 3), (200, 16, 14, 2.6)])
palm((126, 130), (124, 92), (110, 58), 6, 3,
     [(20, 18, 10, 2.8), (60, 16, 2, 2.6), (100, 16, 2, 2.6), (140, 22, 8, 3), (175, 24, 14, 3), (210, 16, 12, 2.4), (-20, 14, 12, 2.4)])
# a little one far off on the horizon
palm((64 - 50, 113), (62 - 50, 104), (68 - 50, 97), 1.6, 1.0,
     [(160, 7, 3, 1.2), (110, 6, 1, 1), (60, 6, 1, 1), (20, 7, 3, 1.2)])

bg = bg.resize((S, S), Image.LANCZOS)

def near(c, pal):
    return min(pal, key=lambda p: sum((p[i] - c[i]) ** 2 for i in range(3)))
bp = bg.load()
for y in range(S):
    for x in range(S):
        bp[x, y] = near(bp[x, y], SCENE)

# where the stock image is plate (and not next to the mark), show the scene
out = base.copy()
op, sp = out.load(), base.load()
fg = Image.new("L", (S, S), 0)
fp = fg.load()
inside = Image.new("L", (S, S), 0)
ip = inside.load()
for y in range(S):
    for x in range(S):
        ip[x, y] = 255 if sp[x, y] == PLATE else 0
# anything non-plate inside the edge ring is the mark: halo it by one pixel
for y in range(S):
    for x in range(S):
        c = sp[x, y]
        if c != PLATE and 4 <= x < S - 4 and 4 <= y < S - 4:
            fp[x, y] = 255
halo = fg.filter(ImageFilter.MaxFilter(3))
hp = halo.load()
for y in range(S):
    for x in range(S):
        if ip[x, y] and (not hp[x, y] or y >= 102):
            op[x, y] = bp[x, y]

cols = set(out.getdata())
print("colors:", len(cols))
assert len(cols) <= 16
out.save("n2ugs-boot-palms-128.png")
out.resize((64, 64), Image.LANCZOS).save("n2ugs-boot-palms-64.png")
out.resize((S * 4, S * 4), Image.NEAREST).save("n2ugs-boot-palms-preview-4x.png")
