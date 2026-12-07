// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 20): each contact's mode. One contact list serves DMR, NXDN and P25, and an ID means a
// different station in each, so a contact may be marked with the mode it belongs to. The radio names a call from a
// contact of the call's mode, else from one of any mode. Kept in the settings area, apart from the contact records
// (other tools read those as they always did):
//   0x8025 contact n's mode in bits 2(n-1)..2(n-1)+1 of the bytes (four contacts a byte, low bits first): 0 any,
//          1 DMR, 2 NXDN, 3 P25; cut after the last byte that isn't 0, absent when every contact is any
// In the model: each contact's c.mode ("dmr", "nxdn", "p25"; absent, or "any", is any mode)

import { decodeArea, getValue, setValue, deleteValue, dedupe, putArea } from "./kv.js?v=f416006cbf";

export const KEY_CONTACT_MODE = 0x8025;
export const MODES = ["any", "dmr", "nxdn", "p25"];
// The IDs each mode's calls carry: [unit, group] ranges (NXDN: 1-65519 units, 65535 is All Call; P25 groups are 16-bit)
export const ID_RANGES = {
	any: { private: [1, 0xFFFFFF], group: [1, 0xFFFFFF] },
	dmr: { private: [1, 0xFFFFFF], group: [1, 0xFFFFFF] },
	nxdn: { private: [1, 65519], group: [1, 65535] },
	p25: { private: [1, 0xFFFFFF], group: [1, 65535] },
};

export function decodeContactModes(m, b) {
	const v = getValue(decodeArea(b).entries, KEY_CONTACT_MODE);
	for (const c of m.contacts) {
		const i = (c.number ?? 0) - 1;
		const md = v && i >= 0 && i >> 2 < v.length ? MODES[(v[i >> 2] >> (2 * (i & 3))) & 3] : "any";
		if (md !== "any") c.mode = md;	// any is the field left out, as a contact from anywhere else has it
	}
}

// After the contacts have numbers
export function encodeContactModes(m, b) {
	const bytes = new Uint8Array(256);
	let hi = 0;
	for (const c of m.contacts) {
		const k = MODES.indexOf(c.mode ?? "any");
		if (!c.number || k <= 0) continue;
		const i = c.number - 1;
		bytes[i >> 2] |= k << (2 * (i & 3));
		hi = Math.max(hi, (i >> 2) + 1);
	}
	const area = decodeArea(b);
	if (area.state === "newer") return;
	const have = getValue(area.entries, KEY_CONTACT_MODE);
	const want = hi ? bytes.slice(0, hi) : null;
	if ((have == null && want == null) || (have && want && have.length === want.length && have.every((x, j) => x === want[j]))) return;
	const entries = dedupe(area.entries);
	putArea(b, want == null ? deleteValue(entries, KEY_CONTACT_MODE) : setValue(entries, KEY_CONTACT_MODE, want));
}

// A contact's ID is out of its mode's range: the range, else null
export function idOutOfRange(c) {
	const r = ID_RANGES[c.mode ?? "any"]?.[c.type === "private" ? "private" : "group"];
	return r && c.type !== "all" && (c.id < r[0] || c.id > r[1]) ? r : null;
}

// W2WFP (w2wfp.md 28): the trunked system a contact belongs to. Its name then shows only on that system's calls, never
// on a conventional (or another system's) call with the same ID. Kept in the settings area:
//   0x8028 byte n-1: contact n's system number (1-255), 0 none; cut after the last that isn't 0, absent when none is
// In the model: c.trunk, a system of m.systems (a trunked one), absent for none
export const KEY_CONTACT_SYS = 0x8028;

export function decodeContactSystems(m, b) {
	const v = getValue(decodeArea(b).entries, KEY_CONTACT_SYS);
	if (!v) return;
	for (const c of m.contacts) {
		const n = v[(c.number ?? 0) - 1] ?? 0;
		const s = n ? (m.systems ?? []).find((x) => x.number === n) : null;
		if (s) c.trunk = s;
	}
}

// After the contacts and systems have their numbers
export function encodeContactSystems(m, b) {
	const bytes = new Uint8Array(1024);
	let hi = 0;
	for (const c of m.contacts) {
		const s = c.trunk;
		if (!c.number || !s || !(m.systems ?? []).includes(s) || !(s.number >= 1 && s.number <= 255)) continue;
		bytes[c.number - 1] = s.number;
		hi = Math.max(hi, c.number);
	}
	const area = decodeArea(b);
	if (area.state === "newer") return;
	const have = getValue(area.entries, KEY_CONTACT_SYS);
	const want = hi ? bytes.slice(0, hi) : null;
	if ((have == null && want == null) || (have && want && have.length === want.length && have.every((x, j) => x === want[j]))) return;
	const entries = dedupe(area.entries);
	putArea(b, want == null ? deleteValue(entries, KEY_CONTACT_SYS) : setValue(entries, KEY_CONTACT_SYS, want));
}
