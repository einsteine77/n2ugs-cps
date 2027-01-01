// SPDX-License-Identifier: MIT
// Copyright (c) 2026 OE4JHW
// Copyright (c) 2026 N2UGS (changes)
// The radio's screen over the programming cable, from EasyDV's site/mirror-link.js
// (https://github.com/AlpineRadioWaves/EasyDV). Two ways, picked by what the radio answers: whole pictures through the
// debug link's packed SCREENSHOT (docs/spec/debuglink.md 3.3), which every N2UGS Firmware has, or only the rows that
// changed, where the firmware offers that. Read only: neither presses a key or changes anything on the radio.
import { decodeBlock } from "../flasher/lz4.js?v=047bf2e6c1";
import { concat, sleep, u16le, u32le } from "../flasher/bytes.js?v=b13dcbcbc9";

const SHOT = 5, PACKED = 3, ROWS = 4, BAD_ARG = 2;
const PAUSE = 320;	// between pictures: the radio holds its own redraws for 250 ms after one (debuglink.md 3.3)
const MISSES = 8;	// replies lost in a row before the radio counts as gone

export class Mirror {
	// link: the flasher's Link; changed(this) after every part of a picture. px: RGBA words of width x height
	constructor(link, changed = () => {}) {
		Object.assign(this, { link, changed, width: 0, height: 0, px: null, on: true, started: null });
	}

	// the panel's size from a reply; returns the bytes of a row at 4 bpp
	size(b) {
		const w = u16le(b, 0), h = u16le(b, 2);
		if (w !== this.width || h !== this.height) Object.assign(this, { width: w, height: h, px: new Uint32Array(w * h).fill(0xFF000000) });
		return (w + 1) >> 1;
	}

	// n rows from first on, at 4 bpp, with the palette (16 RGB565 at pal[at]) they were drawn in
	put(first, n, data, pal, at) {
		const colors = Array.from({ length: 16 }, (_, i) => {
			const c = u16le(pal, at + 2 * i), r = c >> 11, g = (c >> 5) & 63, b = c & 31;
			return ((255 << 24) | (((b << 3) | (b >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((r << 3) | (r >> 2))) >>> 0;
		});
		const w = this.width, stride = (w + 1) >> 1;
		for (let y = 0; y < n; y++) {
			for (let x = 0; x < w; x++) {
				const v = data[y * stride + (x >> 1)];
				this.px[(first + y) * w + x] = colors[x & 1 ? v & 15 : v >> 4];
			}
		}
		this.changed(this);
	}

	// The rows that changed, one reply. True: something came
	async rows(all) {
		const r = await this.link.request(SHOT, new Uint8Array([ROWS, all ? 1 : 0]));
		const stride = this.size(r), n = u16le(r, 8);
		if (n) this.put(u16le(r, 6), n, decodeBlock(r.subarray(42), n * stride), r, 10);
		this.drawing = (r[4] & 2) !== 0;
		return n > 0;
	}

	// A whole picture; false when the radio drew meanwhile (its parts would be of two screens)
	async picture() {
		const parts = [];
		let at = 0, total = 1, frame = null, first = null, stride = 0;
		while (at < total) {
			let r;
			try {
				r = await this.link.request(SHOT, new Uint8Array([at & 255, (at >> 8) & 255, (at >> 16) & 255, 0, PACKED]));
			} catch (e) {
				if (at && e.status === BAD_ARG) return false;	// past the end of a new, shorter picture
				throw e;
			}
			first ??= r;
			frame ??= u32le(r, 22);
			if (r[4] !== 4) throw new Error(`a ${r[4]} bit screen`);
			if (u32le(r, 22) !== frame || (r[26] & 1) || r.length <= 59) return false;
			stride = this.size(r);
			total = u32le(r, 10);
			parts.push(r.subarray(59));
			at += r.length - 59;
		}
		this.put(0, this.height, decodeBlock(concat(...parts), this.height * stride), first, 27);
		return true;
	}

	// Whether the firmware sends changed rows
	async fast() {
		try {
			await this.rows(true);
			return true;
		} catch (e) {
			if (e.status === BAD_ARG) return false;
			throw e;
		}
	}

	// Until on is false or the connection is gone
	async run() {
		const fast = await this.fast();
		this.started?.(fast);
		let all = false, misses = 0;
		while (this.on) {
			try {
				if (!fast) await sleep(await this.picture() ? PAUSE : 60);
				else if (!await this.rows(all)) await sleep(this.drawing ? 3 : 15);
				all = false;
				misses = 0;
			} catch (e) {
				if (this.link.s.lost || ++misses > MISSES) throw e;
				all = true;	// a reply went missing, and its rows with it
			}
		}
	}
}
