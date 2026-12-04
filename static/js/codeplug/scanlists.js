// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 18): scan lists in the Codeplug Editor. A list is a named set of channels from any zone,
// with priority channels, a revert channel (what PTT transmits on during a scan) and its timing; a zone names the list
// it scans. Kept in the settings area so it reads back from the radio:
//   0x8012 + n list n (16 of them): entries (u8), priority 1 kind (u8) and channel (u16), priority 2 the same, revert
//              (u8), dwell, dropout, look-back and look-back while holding (u16, ms), name length (u8), name (UTF-8, at
//              most 16 bytes), then the channels (u16 each)
//   0x8022     byte i is zone i's scan list number + 1 (0: the zone scans its own channels), cut after the last set
// In the model: m.scanLists [{number, name, channels: [channel objects], p1: {kind, ch}, p2: {kind, ch}, revert,
// dwell, dropout, lookback, lookbackB}], and each zone's z.scanList (a list, or null for its own channels)

import { decodeArea, getValue, setValue, deleteValue, dedupe, putArea } from "./kv.js?v=3b7e2e7f9a";

export const KEY_SCANLIST = 0x8012, KEY_ZONE_SCAN = 0x8022;
export const LISTS_MAX = 16;		// lists the key family holds
export const CHANNELS_MAX = 80;		// channels a list holds (the radio's scan set's width)
export const NAME_MAX = 16;
export const HDR = 17;			// the fields before the name: the channels follow the name
// What a priority channel can be (the radio's p1kind/p2kind)
export const PRI = ["none", "channel", "selected"];
// What PTT transmits on during a scan (scan_revert_t of core/radio/scan.h)
export const REVERT = ["selected", "lastCalled", "lastUsed", "priority", "selectedTalkback"];
export const DWELL_DEFAULT = 150, DROPOUT_DEFAULT = 2000, LOOKBACK_DEFAULT = 2000;

export function newScanList(fields = {}) {
	return {
		number: null, name: "", channels: [], p1: { kind: "none", ch: null }, p2: { kind: "none", ch: null },
		revert: "selected", dwell: null, dropout: null, lookback: null, lookbackB: null, ...fields,
	};
}

const u16 = (b, o) => b[o] | (b[o + 1] << 8);
const enc = new TextEncoder(), dec = new TextDecoder();
// A reference's number: the record's, a plain number as read (a channel that is gone), or 0. The model's refNumber,
// written here: model.js imports this module
const refNumber = (x) => (x == null ? 0 : typeof x === "number" ? x : x.number || 0);
const find = (list, n) => list.find((x) => x.number === n) || n;

export function decodeScans(m, b) {
	const e = decodeArea(b).entries;
	const zv = getValue(e, KEY_ZONE_SCAN);
	m.scanLists = [];
	for (let n = 0; n < LISTS_MAX; n++) {
		const v = getValue(e, KEY_SCANLIST + n);
		if (!v || v.length < HDR) continue;
		const nameLen = Math.min(v[16], Math.max(0, v.length - HDR), 255);
		let i = HDR + nameLen;
		const channels = [];
		for (let k = 0; k < v[0] && i + 2 <= v.length; k++, i += 2) channels.push(find(m.channels, u16(v, i)));
		m.scanLists.push({
			number: n + 1,
			name: dec.decode(v.subarray(HDR, HDR + Math.min(nameLen, NAME_MAX))),
			channels,
			p1: { kind: PRI[v[1]] ?? "none", ch: PRI[v[1]] === "channel" ? find(m.channels, u16(v, 2)) : null },
			p2: { kind: PRI[v[4]] ?? "none", ch: PRI[v[4]] === "channel" ? find(m.channels, u16(v, 5)) : null },
			revert: REVERT[v[7]] ?? "selected",
			dwell: u16(v, 8) || null, dropout: u16(v, 10) || null, lookback: u16(v, 12) || null, lookbackB: u16(v, 14) || null,
		});
	}
	const byNumber = new Map(m.scanLists.map((l) => [l.number, l]));
	for (const z of m.zones) {
		const n = z.slot !== undefined && zv && z.slot < zv.length ? zv[z.slot] : 0;
		z.scanList = byNumber.get(n) ?? null;
	}
}

// The keys the lists and the zone map take: 16 list values, null for a list that isn't there, and the zone map cut
// after the last zone that names one. After the channels have their numbers (a list's channels are numbers)
function scanValues(m) {
	const lists = (m.scanLists ?? []).filter((l) => l.number).sort((a, b2) => a.number - b2.number).slice(0, LISTS_MAX);
	const byNumber = new Map(lists.map((l) => [l.number, l]));
	const values = [];
	for (let n = 0; n < LISTS_MAX; n++) {
		const l = byNumber.get(n + 1);
		values.push(l ? listValue(l) : null);
	}
	const map = new Uint8Array(256);
	let hi = 0;
	m.zones.forEach((z, slot) => {
		const num = z.scanList && byNumber.has(z.scanList.number) ? z.scanList.number : 0;
		if (slot >= map.length) return;
		map[slot] = num;
		if (num) hi = Math.max(hi, slot + 1);
	});
	return { values, zoneMap: hi ? map.slice(0, hi) : null };
}

// The area's entries with the scan lists applied. encodeScans writes them, and model.validate measures the area with
// them, so the size the Problems page reports is the size the write gives
export function scanEntries(m, entries) {
	const { values, zoneMap } = scanValues(m);
	let out = dedupe(entries);
	const apply = (key, val) => {
		const have = getValue(out, key);
		if (have == null && val == null) return;
		if (have != null && val != null && have.length === val.length && have.every((x, i) => x === val[i])) return;
		out = val == null ? deleteValue(out, key) : setValue(out, key, val);
	};
	values.forEach((val, n) => apply(KEY_SCANLIST + n, val));
	apply(KEY_ZONE_SCAN, zoneMap);
	return out;
}

function listValue(l) {
	let name = enc.encode(l.name || "");
	if (name.length > NAME_MAX) name = name.subarray(0, NAME_MAX);
	const chans = l.channels.map(refNumber).filter((n) => n).slice(0, CHANNELS_MAX);
	const v = new Uint8Array(HDR + name.length + 2 * chans.length);
	v[0] = chans.length;
	const pri = (kind, ch, o) => {
		v[o] = Math.max(0, PRI.indexOf(kind ?? "none"));
		const n = kind === "channel" ? refNumber(ch) : 0;
		v[o + 1] = n & 0xFF;
		v[o + 2] = n >> 8;
	};
	pri(l.p1?.kind, l.p1?.ch, 1);
	pri(l.p2?.kind, l.p2?.ch, 4);
	v[7] = Math.max(0, REVERT.indexOf(l.revert ?? "selected"));
	const ms = (v2, o) => { v[o] = v2 & 0xFF; v[o + 1] = (v2 >> 8) & 0xFF; };
	ms(l.dwell ?? 0, 8);
	ms(l.dropout ?? 0, 10);
	ms(l.lookback ?? 0, 12);
	ms(l.lookbackB ?? 0, 14);
	v[16] = name.length;
	v.set(name, HDR);
	chans.forEach((n, i) => { v[HDR + name.length + 2 * i] = n & 0xFF; v[HDR + name.length + 2 * i + 1] = n >> 8; });
	return v;
}

// Written only when something named changed, so a save of an unrelated edit leaves the area's bytes (and its CRC) alone
// After the channels have numbers: a list's channels follow its name, and a zone's list is its number in the map
export function encodeScans(m, b) {
	const area = decodeArea(b);
	if (area.state === "newer") return;
	const before = dedupe(area.entries);
	const entries = scanEntries(m, before);
	if (entries.length === before.length && entries.every((e, i) => e === before[i])) return;
	putArea(b, entries);
}

// A list's entries without the channels that are gone, and its priority channels when they left: the editor's edit of
// a list after a channel is deleted (model.remove)
export function tidyScanLists(m, gone) {
	for (const l of m.scanLists ?? []) {
		l.channels = l.channels.filter((c) => !gone.has(c));
		for (const p of [l.p1, l.p2]) if (p && p.kind === "channel" && gone.has(p.ch)) p.kind = p.ch = null;
		if (l.p1 && !l.p1.kind) l.p1 = { kind: "none", ch: null };
		if (l.p2 && !l.p2.kind) l.p2 = { kind: "none", ch: null };
	}
}
