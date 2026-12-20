#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 N2UGS
# N2UGS: the WaveX app grid's tile glyphs (core/ui/ui_w2_styles.c ui_wx_tile), drawn here as vector shapes and stored
# as 2-bit coverage masks: 0 none, 3 full, 1 and 2 the antialiased edge. Original artwork, a plain professional look:
# solid shapes and one stroke weight on a 24-unit grid.
#
#   python3 tools/gen_hub_icons.py [--size 28] [--out core/ui/hub_icons.h] [--png sheet.png]
#
# Needs cairocffi (pip install cairocffi). The header is committed; run this only to change the glyphs.
import argparse
import math

import cairocffi as cairo

SS = 8			# supersampling: drawn at SS x the size, then averaged
STROKE = 2.0		# the one stroke weight, in grid units


def phone(c):
	# A handset: ear and mouth pieces joined by a curved grip
	c.move_to(6.6, 3.2)
	c.curve_to(5.2, 3.0, 3.4, 4.6, 3.3, 6.6)
	c.curve_to(3.1, 13.4, 10.6, 20.9, 17.4, 20.7)
	c.curve_to(19.4, 20.6, 21.0, 18.8, 20.8, 17.4)
	c.line_to(20.6, 15.9)
	c.curve_to(20.5, 15.3, 20.1, 14.9, 19.5, 14.7)
	c.line_to(16.3, 13.8)
	c.curve_to(15.8, 13.7, 15.2, 13.9, 14.9, 14.3)
	c.line_to(13.8, 15.6)
	c.curve_to(11.4, 14.4, 9.6, 12.6, 8.4, 10.2)
	c.line_to(9.7, 9.1)
	c.curve_to(10.1, 8.8, 10.3, 8.2, 10.2, 7.7)
	c.line_to(9.3, 4.5)
	c.curve_to(9.1, 3.9, 8.7, 3.5, 8.1, 3.4)
	c.close_path()
	c.fill()


def contacts(c):
	# A head and shoulders
	c.arc(12, 8, 4.2, 0, 2 * math.pi)
	c.fill()
	c.move_to(3.5, 21)
	c.curve_to(3.5, 16.2, 7.3, 13.8, 12, 13.8)
	c.curve_to(16.7, 13.8, 20.5, 16.2, 20.5, 21)
	c.close_path()
	c.fill()


def rrect(c, x, y, w, h, r):
	c.new_sub_path()
	c.arc(x + w - r, y + r, r, -math.pi / 2, 0)
	c.arc(x + w - r, y + h - r, r, 0, math.pi / 2)
	c.arc(x + r, y + h - r, r, math.pi / 2, math.pi)
	c.arc(x + r, y + r, r, math.pi, 3 * math.pi / 2)
	c.close_path()


def messages(c):
	# An envelope: the body solid, the flap's fold cut out of it
	rrect(c, 2.5, 5, 19, 14, 2)
	c.fill()
	c.set_operator(cairo.OPERATOR_CLEAR)
	c.set_line_width(1.8)
	c.set_line_join(cairo.LINE_JOIN_ROUND)
	c.move_to(4.2, 7.2)
	c.line_to(12, 13)
	c.line_to(19.8, 7.2)
	c.stroke()
	c.set_operator(cairo.OPERATOR_OVER)


def recent(c):
	# A clock face with its hands and a turning arrow: the calls before
	c.set_line_width(STROKE)
	c.set_line_cap(cairo.LINE_CAP_ROUND)
	c.arc(12.5, 12, 8, math.radians(200), math.radians(200 + 300))
	c.stroke()
	# the arrowhead at the arc's open end (lower left)
	a = math.radians(200)
	x, y = 12.5 + 8 * math.cos(a), 12 + 8 * math.sin(a)
	c.move_to(x - 3.6, y - 0.4)
	c.line_to(x + 2.2, y - 1.2)
	c.line_to(x - 0.4, y + 4.4)
	c.close_path()
	c.fill()
	c.set_line_join(cairo.LINE_JOIN_ROUND)
	c.move_to(12.5, 7.5)
	c.line_to(12.5, 12.3)
	c.line_to(15.8, 14.4)
	c.stroke()


def zones(c):
	# Three stacked layers, the top one solid
	c.set_line_width(STROKE)
	c.set_line_join(cairo.LINE_JOIN_ROUND)
	c.set_line_cap(cairo.LINE_CAP_ROUND)
	c.move_to(12, 3)
	c.line_to(21.5, 8)
	c.line_to(12, 13)
	c.line_to(2.5, 8)
	c.close_path()
	c.fill_preserve()
	c.stroke()
	for dy in (4.5, 9):
		c.move_to(2.5, 8 + dy)
		c.line_to(12, 13 + dy)
		c.line_to(21.5, 8 + dy)
		c.stroke()


def channels(c):
	# A list: a square bullet and a line for each of three rows
	c.set_line_width(STROKE)
	c.set_line_cap(cairo.LINE_CAP_ROUND)
	for y in (5.5, 12, 18.5):
		rrect(c, 2.8, y - 1.9, 3.8, 3.8, 0.8)
		c.fill()
		c.move_to(10, y)
		c.line_to(21, y)
		c.stroke()


def tools(c):
	# A wrench across the tile: its round head open to the top right
	c.save()
	c.translate(12, 12)
	c.rotate(math.radians(-45))
	# the handle
	rrect(c, -2.2, -3, 4.4, 14.2, 2.2)
	c.fill()
	# the head: a ring with its jaw cut out
	c.arc(0, -5, 6.2, 0, 2 * math.pi)
	c.fill()
	c.set_operator(cairo.OPERATOR_CLEAR)
	c.rectangle(-2.0, -12, 4.0, 7.4)
	c.fill()
	c.arc(0, -4.8, 2.0, 0, 2 * math.pi)
	c.fill()
	c.set_operator(cairo.OPERATOR_OVER)
	c.restore()


def settings(c):
	# A gear: eight square teeth round a ring, its hub open
	n, ro, ri, hub = 8, 10.2, 7.6, 3.1
	c.move_to(12 + ri, 12)
	for k in range(n):
		a0 = 2 * math.pi * k / n
		half = math.pi / n * 0.55
		for a, r in ((a0 - half * 1.25, ri), (a0 - half, ro), (a0 + half, ro), (a0 + half * 1.25, ri)):
			c.line_to(12 + r * math.cos(a), 12 + r * math.sin(a))
		c.arc(12, 12, ri, a0 + half * 1.25, a0 + 2 * math.pi / n - half * 1.25)
	c.close_path()
	c.fill()
	c.set_operator(cairo.OPERATOR_CLEAR)
	c.arc(12, 12, hub, 0, 2 * math.pi)
	c.fill()
	c.set_operator(cairo.OPERATOR_OVER)


def pin(c):
	# A location pin, its center open
	c.move_to(12, 22)
	c.curve_to(9, 18.5, 4.5, 14, 4.5, 9.8)
	c.arc(12, 9.5, 7.5, math.pi, 2 * math.pi)
	c.curve_to(19.5, 14, 15, 18.5, 12, 22)
	c.close_path()
	c.fill()
	c.set_operator(cairo.OPERATOR_CLEAR)
	c.arc(12, 9.5, 2.9, 0, 2 * math.pi)
	c.fill()
	c.set_operator(cairo.OPERATOR_OVER)


def scan(c):
	# A radar scope: its ring, a sweep and the echo it found
	c.set_line_width(STROKE)
	c.arc(12, 12, 9, 0, 2 * math.pi)
	c.stroke()
	c.move_to(12, 12)
	c.arc(12, 12, 7.0, math.radians(-110), math.radians(-25))
	c.close_path()
	c.fill()
	c.arc(8.4, 15.6, 1.6, 0, 2 * math.pi)
	c.fill()


def aprs(c):
	# A mast sending: the tower and two waves either side
	c.move_to(12, 9)
	c.line_to(16.2, 21.5)
	c.line_to(14, 21.5)
	c.line_to(12, 15)
	c.line_to(10, 21.5)
	c.line_to(7.8, 21.5)
	c.close_path()
	c.fill()
	c.arc(12, 8.3, 2.3, 0, 2 * math.pi)
	c.fill()
	c.set_line_width(STROKE)
	c.set_line_cap(cairo.LINE_CAP_ROUND)
	for r in (5.2, 9):
		for side in (-1, 1):
			mid = 0 if side == 1 else math.pi
			c.arc(12, 8.3, r, mid - math.radians(38), mid + math.radians(38))
			c.stroke()


# In UI_ICON_* order (core/ui/ui_screens.h), UI_ICON_NONE first
ICONS = [
	("NONE", None), ("PHONE", phone), ("CONTACTS", contacts), ("MESSAGES", messages), ("RECENT", recent),
	("ZONES", zones), ("CHANNELS", channels), ("TOOLS", tools), ("SETTINGS", settings), ("MAP", pin),
	("SCAN", scan), ("APRS", aprs),
]


def render(fn, size):
	big = size * SS
	surf = cairo.ImageSurface(cairo.FORMAT_A8, big, big)
	c = cairo.Context(surf)
	c.scale(big / 24.0, big / 24.0)
	c.set_source_rgba(0, 0, 0, 1)
	fn(c)
	surf.flush()
	stride = surf.get_stride()
	data = bytes(surf.get_data())
	out = []
	for y in range(size):
		for x in range(size):
			s = 0
			for yy in range(SS):
				row = (y * SS + yy) * stride + x * SS
				s += sum(data[row:row + SS])
			cov = s / (SS * SS * 255.0)
			out.append(min(3, int(cov * 3 + 0.5)))
	return out


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument("--size", type=int, default=28)
	ap.add_argument("--out", default="core/ui/hub_icons.h")
	ap.add_argument("--png")
	a = ap.parse_args()
	n = a.size
	glyphs = [(name, render(fn, n) if fn else None) for name, fn in ICONS]
	with open(a.out, "w") as f:
		f.write("// SPDX-License-Identifier: GPL-3.0-or-later\n// Copyright (c) 2026 N2UGS\n")
		f.write("// Generated by tools/gen_hub_icons.py: the WaveX app grid's tile glyphs, 2-bit coverage, 4 pixels a\n")
		f.write("// byte, the first in the low bits, rows top down. Do not edit: change the script and run it again.\n")
		f.write("#ifndef UI_HUB_ICONS_H\n#define UI_HUB_ICONS_H\n\n#include <stdint.h>\n\n")
		f.write(f"#define HUB_ICON_PX\t{n}\n#define HUB_ICON_BYTES\t{(n * n + 3) // 4}\n#define HUB_ICON_COUNT\t{len(ICONS)}\n\n")
		f.write("static const uint8_t hub_icon_bits[HUB_ICON_COUNT][HUB_ICON_BYTES] = {\n")
		for name, px in glyphs:
			if px is None:
				f.write(f"\t{{ 0 }},\t// {name}\n")
				continue
			b = []
			for i in range(0, len(px), 4):
				v = 0
				for k, p in enumerate(px[i:i + 4]):
					v |= p << (2 * k)
				b.append(v)
			f.write(f"\t{{\t// {name}\n")
			for i in range(0, len(b), 16):
				f.write("\t\t" + ", ".join(f"0x{x:02x}" for x in b[i:i + 16]) + ",\n")
			f.write("\t},\n")
		f.write("};\n\n#endif\n")
	if a.png:
		from PIL import Image
		sc = 6
		img = Image.new("RGB", ((n + 4) * len(ICONS) * sc, (n + 4) * sc), (40, 44, 52))
		for i, (_, px) in enumerate(glyphs):
			if px is None:
				continue
			for y in range(n):
				for x in range(n):
					v = px[y * n + x] * 85
					if v:
						for yy in range(sc):
							for xx in range(sc):
								img.putpixel(((i * (n + 4) + 2 + x) * sc + xx, (2 + y) * sc + yy),
									     (40 + (215 * v) // 255, 44 + (211 * v) // 255, 52 + (203 * v) // 255))
		img.save(a.png)


if __name__ == "__main__":
	main()
