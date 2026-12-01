// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 37): talkgroups and contacts in folders. One contact table holds both, as the radio reads
// it (group contacts are talkgroups, private ones are radios); the Talkgroups and Contacts tabs show it as a tree:
// Conventional or Trunked (each trunked system its own folder), then a group (a folder of talkgroups or radios) or a
// single entry. Nothing here changes a contact record: the folders, a radio's zone and a channel's contact list are
// kept in the settings area, apart from the records, so every other tool reads the contacts as before:
//   0x8034 the folders: a count, then per folder flags (bit 0 a group of radios, else of talkgroups; bits 1-2 its mode,
//          contactmodes.js MODES; bits 3-4 its timeslot, 0 each talkgroup's own), its trunked system's number (0
//          none), the name's length and its UTF-8 bytes (16 at most)
//   0x8035 byte n-1: contact n's folder, its index + 1 (0 none); cut after the last that isn't 0
//   0x8036 byte n-1: contact n's zone, its index + 1 (0 none), radios only; cut the same way
//   0x8037 byte n-1: channel n's contact list, a radios folder's index + 1 in bits 0-6 (0 none), bit 7 private calls
//          allowed from it; cut the same way
// Absent when nothing uses it. In the model: m.folders [{name, kind "tg" | "unit", mode, ts, trunk}], c.folder and
// c.zone on a contact, ch.clist and ch.privCalls on a channel. The radio names a call from every contact as it always
// has; ch.clist and ch.privCalls are for the radio's private call picker (w2wfp.md 37.3)

import { decodeArea, getValue, setValue, deleteValue, dedupe, putArea } from "./kv.js?v=1d6c7e0b1c";
import { MODES } from "./contactmodes.js?v=1fee985559";

export const KEY_FOLDERS = 0x8034, KEY_CFOLDER = 0x8035, KEY_CZONE = 0x8036, KEY_CH_CLIST = 0x8037;
export const FOLDERS_MAX = 100;	// 7 bits for a channel's list, with room past it
export const FOLDER_NAME_MAX = 16;

const enc = new TextEncoder(), dec = new TextDecoder();

// A contact is a talkgroup (a group or all call) or a radio
export const isTalkgroup = (c) => c.type !== "private";

export function newFolder(fields = {}) {
	return { name: "", kind: "tg", mode: "any", ts: 0, trunk: null, ...fields };
}

export function decodeFolders(m, b) {
	const entries = decodeArea(b).entries;
	m.folders = [];
	const fv = getValue(entries, KEY_FOLDERS);
	if (fv && fv.length) {
		let i = 1;
		for (let k = 0; k < fv[0] && i + 3 <= fv.length; k++) {
			const flags = fv[i], sys = fv[i + 1], len = Math.min(fv[i + 2], FOLDER_NAME_MAX);
			if (i + 3 + len > fv.length) break;
			m.folders.push({
				name: dec.decode(fv.subarray(i + 3, i + 3 + len)),
				kind: flags & 1 ? "unit" : "tg",
				mode: MODES[(flags >> 1) & 3],
				ts: (flags >> 3) & 3,
				trunk: sys ? (m.systems ?? []).find((s) => s.number === sys) ?? null : null,
			});
			i += 3 + len;
		}
	}
	const cf = getValue(entries, KEY_CFOLDER), cz = getValue(entries, KEY_CZONE);
	for (const c of m.contacts) {
		const n = (c.number ?? 0) - 1;
		if (n < 0) continue;
		const f = cf && n < cf.length && cf[n] ? m.folders[cf[n] - 1] : null;
		if (f && (f.kind === "unit") === !isTalkgroup(c)) c.folder = f;
		const z = cz && n < cz.length && cz[n] ? m.zones[cz[n] - 1] : null;
		if (z && !isTalkgroup(c)) c.zone = z;
	}
	const cl = getValue(entries, KEY_CH_CLIST);
	if (cl) {
		for (const ch of m.channels) {
			const n = (ch.number ?? 0) - 1;
			if (n < 0 || n >= cl.length || !cl[n]) continue;
			const f = m.folders[(cl[n] & 0x7F) - 1];
			if (f?.kind === "unit") ch.clist = f;
			if (cl[n] & 0x80) ch.privCalls = true;
		}
	}
}

// The folders' bytes (exported for the tests)
export function folderBytes(m) {
	const out = [Math.min(m.folders.length, FOLDERS_MAX)];
	for (const f of m.folders.slice(0, FOLDERS_MAX)) {
		let name = enc.encode(f.name ?? "");
		while (name.length > FOLDER_NAME_MAX) name = enc.encode((f.name = [...f.name].slice(0, -1).join("")));
		const sys = f.trunk && (m.systems ?? []).includes(f.trunk) && f.trunk.number >= 1 && f.trunk.number <= 255 ? f.trunk.number : 0;
		const mode = Math.max(0, MODES.indexOf(f.mode ?? "any"));
		out.push((f.kind === "unit" ? 1 : 0) | (mode << 1) | ((f.ts & 3) << 3), sys, name.length, ...name);
	}
	return Uint8Array.from(out);
}

// One byte per record, cut after the last that isn't 0; null when all are 0
function perRecord(items, max, value) {
	const bytes = new Uint8Array(max);
	let hi = 0;
	for (const x of items) {
		if (!x.number || x.number > max) continue;
		const v = value(x);
		if (!v) continue;
		bytes[x.number - 1] = v;
		hi = Math.max(hi, x.number);
	}
	return hi ? bytes.slice(0, hi) : null;
}

// After the contacts, channels and systems have their numbers
export function encodeFolders(m, b, limits) {
	m.folders ??= [];
	const area = decodeArea(b);
	if (area.state === "newer") return;
	const live = m.folders.slice(0, FOLDERS_MAX);
	const idx = (f) => {
		const i = live.indexOf(f);
		return i < 0 ? 0 : i + 1;
	};
	const want = {
		[KEY_FOLDERS]: live.length ? folderBytes(m) : null,
		[KEY_CFOLDER]: perRecord(m.contacts, limits.contacts, (c) => (c.folder && (c.folder.kind === "unit") === !isTalkgroup(c) ? idx(c.folder) : 0)),
		[KEY_CZONE]: perRecord(m.contacts, limits.contacts, (c) => {
			const z = !isTalkgroup(c) && c.zone ? m.zones.indexOf(c.zone) : -1;
			return z >= 0 && z < 255 ? z + 1 : 0;
		}),
		[KEY_CH_CLIST]: perRecord(m.channels, limits.channels, (ch) => {
			const f = ch.clist?.kind === "unit" ? idx(ch.clist) : 0;
			return (f & 0x7F) | (ch.privCalls ? 0x80 : 0);
		}),
	};
	let entries = dedupe(area.entries), changed = false;
	for (const [k, v] of Object.entries(want)) {
		const key = Number(k), have = getValue(entries, key);
		if ((have == null && v == null) || (have && v && have.length === v.length && have.every((x, j) => x === v[j]))) continue;
		entries = v == null ? deleteValue(entries, key) : setValue(entries, key, v);
		changed = true;
	}
	if (changed) putArea(b, entries);
}

// A folder deleted: its members go with it (a group is its entries), and channels lose it as their contact list
export function removeFolder(m, f, removeContacts) {
	const members = m.contacts.filter((c) => c.folder === f);
	removeContacts(members);
	m.folders = m.folders.filter((x) => x !== f);
	for (const ch of [...m.channels, ...(m.vfo ?? [])]) if (ch && ch.clist === f) ch.clist = null;
}
