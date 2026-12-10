// SPDX-License-Identifier: MIT
// Copyright (c) 2026 lyra XE1POC
// The boot screen preview for the Radio tab: draws the radio's start-up screen on a canvas, from the codeplug's
// boot text and its optional custom image. The built-in photo is drawn as a neutral placeholder.
//
// Geometry follows the firmware's kawaii boot screen (ui_screens.c kawaii_boot): a 220x310 visible area, the
// photo card 192x192 at (14, 35), the boot lines centred from y = 35 + 192 + 12, and the board and version in
// tiny type along the bottom. Colours are the same rose paper/card/ink family, as shown on the panel.

import { N2UGS_SPLASH_EDGE, N2UGS_SPLASH_PAL, N2UGS_SPLASH_RLE } from "./n2ugssplash.js?v=9ad1a602aa";
import { BOOT_IMAGE_EDGE, bootImageValid, BOOT_COLOR_EDGE, bootColorValid, bootColorPalette, bootColorIndex } from "../codeplug/bootimage.js?v=79e55e5779";

export const BOOT_PREVIEW_WIDTH = 220;
export const BOOT_PREVIEW_HEIGHT = 310;

const PAPER = "#fbeeee";	// the screen's rose paper
const CARD = "#f6dbe2";		// the card behind the photo
const PHOTO = "#f1e2e6";	// the factory photo's placeholder
const PHOTO_EDGE = "#c9a3ad";
const INK = "#33252a";
const MUTED = "#7a5560";

export function drawBootPreview(ctx, { line1 = "", line2 = "", model = "DM-32UV", version = "", photoLabel = "Factory photo", bootImage = null, bootColor = null, splash = null } = {}) {
	const W = BOOT_PREVIEW_WIDTH, H = BOOT_PREVIEW_HEIGHT;
	const side = 192, x = (W - side) / 2, y = 35;
	const color = bootColorValid(bootColor);
	const palette = color ? bootColorPalette(bootColor).map((rgb) => `rgb(${rgb.join(",")})`)
		: [PAPER, "#b8abb5", "#786869", INK];
	ctx.fillStyle = palette[0];
	ctx.fillRect(0, 0, W, H);
	if (color || bootImageValid(bootImage)) {
		const edge = color ? BOOT_COLOR_EDGE : BOOT_IMAGE_EDGE;
		const top = Math.floor((H - W) / 2);
		for (let y = 0; y < edge; y++) {
			for (let x = 0; x < edge; x++) {
				const i = y * edge + x;
				const index = color ? bootColorIndex(bootColor, i) : (bootImage[i >> 2] >> (6 - 2 * (i & 3))) & 3;
				if (!index) continue;
				ctx.fillStyle = palette[index];
				const left = Math.ceil(x * W / edge), right = Math.ceil((x + 1) * W / edge);
				const y0 = Math.ceil(y * W / edge), y1 = Math.ceil((y + 1) * W / edge);
				ctx.fillRect(left, top + y0, right - left, y1 - y0);
			}
		}
		return;
	}
	// N2UGS firmware: with no image of the owner's, the built-in start screen (firmware ui_screens.c draw_n2ugs_splash)
	if (splash == null || splash === 0) return drawN2ugs(ctx, { line1, line2, model, version });
	// the screen's edge, so the preview reads as a screen on the page
	ctx.strokeStyle = MUTED;
	ctx.lineWidth = 1;
	ctx.strokeRect(0.5, 0.5, W - 1, H - 1);
	// the card and the factory photo's place in it
	ctx.fillStyle = CARD;
	ctx.fillRect(x - 5, y - 5, side + 10, side + 10);
	ctx.fillStyle = PHOTO;
	ctx.fillRect(x, y, side, side);
	ctx.strokeStyle = PHOTO_EDGE;
	ctx.setLineDash([6, 4]);
	ctx.strokeRect(x + 0.5, y + 0.5, side - 1, side - 1);
	ctx.setLineDash([]);
	ctx.fillStyle = MUTED;
	ctx.font = "13px system-ui, sans-serif";
	ctx.textAlign = "center";
	ctx.textBaseline = "middle";
	ctx.fillText(photoLabel, W / 2, y + side / 2);
	// the owner's lines, as the radio shows them: centred, an empty one left out
	ctx.fillStyle = INK;
	ctx.font = "600 19px system-ui, sans-serif";
	ctx.textBaseline = "alphabetic";
	const ly = y + side + 12;
	if (line1) ctx.fillText(line1, W / 2, ly + 19);
	if (line2) ctx.fillText(line2, W / 2, ly + 45);
	// the board and version along the bottom
	const foot = [model, version].filter(Boolean).join("  ");
	if (foot) {
		ctx.fillStyle = MUTED;
		ctx.font = "11px system-ui, sans-serif";
		ctx.fillText(foot, W / 2, H - 8);
	}
}

const rgb565 = (c) => `rgb(${(c >> 11) * 255 / 31 | 0},${((c >> 5) & 63) * 255 / 63 | 0},${(c & 31) * 255 / 31 | 0})`;

// The N2UGS start screen as the radio draws it: the 128 px mark pixel for pixel, the boot lines under it (line 1 large,
// line 2 in the dim color), the board and version along the foot, on the dark theme's black
function drawN2ugs(ctx, { line1, line2, model, version }) {
	const W = BOOT_PREVIEW_WIDTH, H = BOOT_PREVIEW_HEIGHT, E = N2UGS_SPLASH_EDGE;
	const f1 = 26, f2 = 20, tiny = 12, gap = 14;
	ctx.fillStyle = "#000";
	ctx.fillRect(0, 0, W, H);
	const total = E + (line1 ? gap + f1 : 0) + (line2 ? f2 + 4 : 0);
	let y = Math.max(0, Math.floor((H - tiny - total) / 2));
	const x0 = Math.floor((W - E) / 2);
	let x = 0, row = 0;
	for (const b of N2UGS_SPLASH_RLE) {
		const c = b >> 4, run = (b & 15) + 1;
		if (c) {
			ctx.fillStyle = rgb565(N2UGS_SPLASH_PAL[c]);
			ctx.fillRect(x0 + x, y + row, run, 1);
		}
		x += run;
		if (x >= E) { x = 0; row++; }
	}
	y += E + gap;
	ctx.textAlign = "center";
	ctx.textBaseline = "top";
	if (line1) {
		ctx.fillStyle = "#f2f2f2";
		ctx.font = `600 ${f1}px ui-monospace, Menlo, Consolas, monospace`;
		ctx.fillText(line1, W / 2, y);
		y += f1 + 4;
	}
	if (line2) {
		ctx.fillStyle = "#a8a8a8";
		ctx.font = `${f2}px ui-monospace, Menlo, Consolas, monospace`;
		ctx.fillText(line2, W / 2, y);
	}
	const foot = [model, version].filter(Boolean).join(" ");
	if (foot) {
		ctx.fillStyle = "#a8a8a8";
		ctx.font = `${tiny}px ui-monospace, Menlo, Consolas, monospace`;
		ctx.textBaseline = "alphabetic";
		ctx.fillText(foot, W / 2, H - 3);
	}
}
