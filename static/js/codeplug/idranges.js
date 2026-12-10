// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// ID ranges (N2UGS firmware, core/codeplug/id_ranges.h): a name for a span of digital unit IDs, such as
// 111500-111599 "APD Portable". A private call (DMR, P25, NXDN) whose ID no contact names shows the narrowest range's
// name; an exact contact wins, and a range beats the DMR ID database. They live at EEPROM image 0x6060-0x74FF, between
// the two parts qdmr transfers. Little endian:
//   header  16 bytes: "RFIR", version 1, record length 24, u16 records, u32 CRC-32 of the records, 4 bytes 0xFF
//   then    24 bytes a range: u32 first ID, u32 last ID, the name in 16 bytes, NUL padded (Latin-1)
// In the model: m.idRanges = [{ name, lo, hi }].

import { ID_RANGE_AREA } from "./image.js?v=703fd88836";
import { crc32 } from "./firetones.js?v=09e87e44fc";

export { ID_RANGE_AREA };
const AREA_BYTES = ID_RANGE_AREA[1] - ID_RANGE_AREA[0];
const HEADER = 16;
const REC = 24;
export const ID_RANGE_NAME = 16;
export const ID_RANGE_MAX = Math.floor((AREA_BYTES - HEADER) / REC);	// 219
export const ID_MAX = 0xFFFFFF;

const u16 = (b, o) => b[o] | (b[o + 1] << 8);
const u32 = (b, o) => (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0;
const put32 = (b, o, v) => { b[o] = v & 0xFF; b[o + 1] = (v >> 8) & 0xFF; b[o + 2] = (v >> 16) & 0xFF; b[o + 3] = (v >>> 24) & 0xFF; };
const latin1 = (s) => Array.from(String(s), (ch) => { const c = ch.charCodeAt(0); return c < 256 ? c : 0x3F; });
const MAGIC = [0x52, 0x46, 0x49, 0x52];	// "RFIR"

export function newIdRange(list) {
	const last = list.reduce((hi, r) => Math.max(hi, r.hi || 0), 0);
	const lo = Math.min(last + 1, ID_MAX);
	return { name: "UNITS", lo, hi: Math.min(lo + 99, ID_MAX) };
}

export function decodeIdRanges(m, bytes) {
	m.idRanges = [];
	const a = bytes.subarray(ID_RANGE_AREA[0], ID_RANGE_AREA[1]);
	if (a.length < HEADER || MAGIC.some((x, i) => a[i] !== x) || a[4] !== 1 || a[5] !== REC) return;
	const n = u16(a, 6);
	if (n === 0 || n > ID_RANGE_MAX || crc32(a.subarray(HEADER, HEADER + n * REC)) !== u32(a, 8)) return;
	for (let i = 0; i < n; i++) {
		const o = HEADER + i * REC;
		let name = "";
		for (let k = 0; k < ID_RANGE_NAME && a[o + 8 + k]; k++) name += String.fromCharCode(a[o + 8 + k]);
		m.idRanges.push({ name, lo: u32(a, o), hi: u32(a, o + 4) });
	}
}

// The ranges that go to the radio: whole ones only (a bad row is a problem, not written)
const usable = (r) => r && r.name && r.lo >= 1 && r.hi >= r.lo && r.hi <= ID_MAX;

export function encodeIdRanges(m, bytes) {
	const a = bytes.subarray(ID_RANGE_AREA[0], ID_RANGE_AREA[1]);
	const list = (m.idRanges || []).filter(usable).slice(0, ID_RANGE_MAX);
	if (!list.length) {
		if (MAGIC.every((x, i) => a[i] === x)) a.fill(0xFF);	// ours, now empty; anything else is left alone
		return;
	}
	a.fill(0xFF);
	a.set(MAGIC, 0);
	a[4] = 1;
	a[5] = REC;
	a[6] = list.length & 0xFF;
	a[7] = list.length >> 8;
	list.forEach((r, i) => {
		const o = HEADER + i * REC;
		put32(a, o, r.lo);
		put32(a, o + 4, r.hi);
		a.fill(0, o + 8, o + 8 + ID_RANGE_NAME);
		a.set(latin1(r.name).slice(0, ID_RANGE_NAME), o + 8);
	});
	put32(a, 8, crc32(a.subarray(HEADER, HEADER + list.length * REC)));
}

export function validateIdRanges(m, err, warn) {
	const list = m.idRanges || [];
	for (const r of list) {
		if (!r.name) err("idRanges", r, "name", "no_name");
		if (!(r.lo >= 1 && r.lo <= ID_MAX)) err("idRanges", r, "lo", "id_range_id", { max: ID_MAX });
		if (!(r.hi >= 1 && r.hi <= ID_MAX)) err("idRanges", r, "hi", "id_range_id", { max: ID_MAX });
		else if (r.hi < r.lo) err("idRanges", r, "hi", "id_range_order");
	}
	// The same span twice: the radio shows the first one's name
	const seen = new Map();
	for (const r of list.filter(usable)) {
		const k = `${r.lo}-${r.hi}`;
		if (seen.has(k)) warn("idRanges", r, "lo", "id_range_same", { name: seen.get(k).name });
		else seen.set(k, r);
	}
	if (list.length > ID_RANGE_MAX) err("idRanges", null, null, "id_range_many", { max: ID_RANGE_MAX });
}

// How many IDs a range covers, and which other ranges it overlaps (the narrower one names an ID in both)
export function idRangeSize(r) {
	return r.hi >= r.lo ? r.hi - r.lo + 1 : 0;
}
