// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 7): KPG-style systems and personalities in the Codeplug Editor. A system groups
// personalities of one protocol and holds settings they share; a personality is a channel record; a zone entry is a
// personality, or a linked copy of one carrying its own name or Scan Add. All of it is the editor's: the radio reads
// plain channels and zones. Kept in the settings area so it reads back from the radio:
//   0x8008 systems: count, then per system protocol (PROTOS index), squelch (0xFF none), TOT s (u16, 0xFFFF none),
//          name length, name (UTF-8, at most 16 bytes)
//   0x8009 membership: byte n - 1 is channel n's system + 1 (0 none), cut after the last member
//   0x800A links: per linked copy, its channel number and its personality's (u16 each)
//   0x800B Group ID Scan: byte i is system i's RX group list number (0: per channel), cut after the last set
//   0x800E analog bandwidth: byte i is system i's (0 per channel, 1 Narrow 12.5 kHz, 2 Wide 25 kHz), cut after the last set
//   A trunked system (p25t, dmrt) is a front for one of the channel-mode layer's systems (channelmodes.js: the
//   site, control channels, identity): 0x8008 then ends with one byte per system, that system's number (0 none),
//   present only when some system is trunked. Its personalities are talk groups: channels of the trunked kind
// In the model: m.w2systems [{name, proto, squelch, tot, bw (12.5, 25, null per channel), rxList (an m.rxLists object, null per channel), trunk (the
// m.systems object, trunked only)}], each channel's
// w2sys (index, -1 none) and w2link (the personality object a copy follows, null)

import { decodeArea, getValue, setValue, deleteValue, dedupe, putArea } from "./kv.js?v=4217a3fb1e";

export const KEY_SYSTEMS = 0x8008, KEY_SYSMAP = 0x8009, KEY_LINKS = 0x800A, KEY_SCANLISTS = 0x800B, KEY_BW = 0x800E;
// Stored as the index: a new protocol goes at the end
export const PROTOS = ["fm", "dmr", "nxdn", "p25", "p25t", "dmrt", "mixed"];
// The trunked protocols: the channel kind of their talk groups and the type of the system behind them (modes.js)
export const TRUNK = { p25t: { kind: 3, type: 3 }, dmrt: { kind: 1, type: 1 } };
// The protocols whose system may stand for a channel-mode system (s.trunk): the trunked ones, and NXDN, whose system
// holds the radio ID its channels send (w2wfp.md 10)
export const LINKED = { p25t: { kind: 3, type: 3 }, dmrt: { kind: 1, type: 1 }, nxdn: { kind: 4, type: 4 } };
// The channel modes a system of each protocol holds, as the channel form names them ("fm", "dmr", "k<kind>"): every
// system takes analog channels too, and a mixed one every conventional mode (a county's table of DMR, NXDN and P25)
export const ALLOWED = { fm: ["fm"], dmr: ["dmr", "fm"], nxdn: ["k4", "fm"], p25: ["k2", "fm"], p25t: ["k3", "fm"], dmrt: ["k1", "fm"],
	mixed: ["fm", "dmr", "k4", "k2"] };
export const modeKey = (c) => (c.kind ? `k${c.kind}` : c.mode);
export const fits = (s, c) => !s || (ALLOWED[s.proto] ?? []).includes(modeKey(c));
// The protocol a channel of this mode belongs to on its own
export const protoFor = (c) => ({ k4: "nxdn", k2: "p25", k3: "p25t", k1: "dmrt" })[modeKey(c)] ?? (c.mode === "dmr" ? "dmr" : "fm");
export const SYSTEMS_MAX = 64;
const NAME_MAX = 16;
// What a linked copy keeps of its own; the rest follows its personality
const OWN = ["number", "name", "zoneSkip", "allSkip", "w2link", "w2sys"];
// Fields that hold a private object, not a reference to another table's record: copied, never shared
const PRIVATE = ["params", "tagRaw"];

export function decodeKpg(m, b) {
	const e = decodeArea(b).entries;
	const sv = getValue(e, KEY_SYSTEMS), mv = getValue(e, KEY_SYSMAP), lv = getValue(e, KEY_LINKS), gv = getValue(e, KEY_SCANLISTS), bv = getValue(e, KEY_BW);
	const dec = new TextDecoder();
	m.w2systems = [];
	let trunkNos = null;
	if (sv && sv.length) {
		let i = 1;
		for (let k = 0; k < sv[0] && i + 5 <= sv.length; k++) {
			const len = Math.min(sv[i + 4], NAME_MAX);
			const tot = sv[i + 2] | (sv[i + 3] << 8);
			m.w2systems.push({ name: dec.decode(sv.subarray(i + 5, i + 5 + len)), proto: PROTOS[sv[i]] ?? "fm",
				squelch: sv[i + 1] === 0xFF ? null : sv[i + 1], tot: tot === 0xFFFF ? null : tot });
			i += 5 + len;
		}
		if (i + m.w2systems.length <= sv.length) trunkNos = sv.subarray(i, i + m.w2systems.length);
	}
	const byNum = new Map(m.channels.map((c) => [c.number, c]));
	for (const c of m.channels) {
		const s = mv && c.number - 1 < mv.length ? mv[c.number - 1] : 0;
		c.w2sys = s > 0 && s <= m.w2systems.length ? s - 1 : -1;
		c.w2link = null;
	}
	if (lv) {
		for (let i = 0; i + 4 <= lv.length; i += 4) {
			const copy = byNum.get(lv[i] | (lv[i + 1] << 8)), per = byNum.get(lv[i + 2] | (lv[i + 3] << 8));
			if (copy && per && copy !== per && !per.w2link) copy.w2link = per;
		}
	}
	m.w2systems.forEach((s, i) => {
		s.bw = bv && i < bv.length ? ({ 1: 12.5, 2: 25 })[bv[i]] ?? null : null;
		s.rxList = gv && i < gv.length && gv[i] ? (m.rxLists ?? []).find((l) => l.number === gv[i]) ?? null : null;
	});
	// A trunked (or NXDN) system's system: as stored, else its first channel's, else (trunked) one of its type and name
	m.w2systems.forEach((s, i) => {
		const tr = LINKED[s.proto];
		if (!tr) return;
		const ok = (x) => x && typeof x === "object" && x.type === tr.type;
		const stored = trunkNos?.[i] ? (m.systems ?? []).find((x) => x.number === trunkNos[i]) : null;
		const first = m.channels.find((c) => c.w2sys === i && !c.w2link && ok(c.system))?.system;
		const named = TRUNK[s.proto] ? (m.systems ?? []).find((x) => x.type === tr.type && x.name === s.name) : null;
		s.trunk = [stored, first, named].find(ok) ?? null;
	});
}

// A personality's fields onto its linked copy (all but OWN)
export function followPersonality(copy) {
	const p = copy.w2link;
	for (const k of Object.keys(p)) {
		if (OWN.includes(k)) continue;
		const v = p[k];
		copy[k] = PRIVATE.includes(k) && v != null && typeof v === "object" ? structuredClone(v) : Array.isArray(v) ? v.slice() : v;
	}
	copy.w2sys = p.w2sys;
}

// Before a save: linked copies follow their personalities (a copy whose personality is gone keeps what it has and stands
// alone), and every system's shared settings go onto its personalities
export function syncKpg(m) {
	const live = new Set(m.channels);
	for (const c of m.channels) {
		if (c.w2link && !live.has(c.w2link)) c.w2link = null;
		if (c.w2link) followPersonality(c);
	}
	for (const c of m.channels) {
		const s = m.w2systems?.[c.w2sys];
		if (!s) continue;
		// a talk group points at its system's trunked system (a system deleted elsewhere: none)
		if (TRUNK[s.proto] && c.kind === TRUNK[s.proto].kind) {
			const live = s.trunk && (m.systems ?? []).includes(s.trunk) ? s.trunk : null;
			if (c.system !== live) c.system = live;
		}
		// an NXDN channel takes its system's NXDN system (its radio ID) when the system has one
		if (s.proto === "nxdn" && c.kind === 4 && s.trunk && (m.systems ?? []).includes(s.trunk)) c.system = s.trunk;
		if (s.rxList && !(m.rxLists ?? []).includes(s.rxList)) s.rxList = null;	// the list was deleted
		// Group ID Scan: every digital channel of the system hears the system's list
		// (not NXDN: its receive doesn't read the list, and its PTT would call the list's first group)
		if (s.rxList && c.kind !== 4 && (c.kind || c.mode === "dmr")) c.rxList = s.rxList;
		if (s.tot != null) c.tot = s.tot;
		// Analog bandwidth (Kenwood Wide/Narrow): every analog channel of the system
		if (s.bw != null && !c.kind && c.mode === "fm") c.bw = s.bw;
		if (s.squelch != null) c.squelch = s.squelch;
	}
}

function put(b, key, v) {
	const area = decodeArea(b);
	if (area.state === "newer") return;
	const have = getValue(area.entries, key);
	if ((have == null && v == null) || (have != null && v != null && have.length === v.length && have.every((x, i) => x === v[i]))) return;
	const entries = dedupe(area.entries);
	putArea(b, v == null ? deleteValue(entries, key) : setValue(entries, key, v));
}

// After the channels have numbers and records
export function encodeKpg(m, b) {
	const sys = (m.w2systems || []).slice(0, SYSTEMS_MAX);
	const enc = new TextEncoder();
	const s = [sys.length];
	for (const x of sys) {
		let nb = enc.encode(x.name || "");
		if (nb.length > NAME_MAX) nb = nb.subarray(0, NAME_MAX);
		const tot = x.tot ?? 0xFFFF;
		s.push(Math.max(0, PROTOS.indexOf(x.proto)), x.squelch ?? 0xFF, tot & 0xFF, (tot >> 8) & 0xFF, nb.length, ...nb);
	}
	if (sys.some((x) => LINKED[x.proto] && x.trunk)) {
		for (const x of sys) s.push(LINKED[x.proto] && x.trunk?.number && (m.systems ?? []).includes(x.trunk) ? x.trunk.number : 0);
	}
	const map = new Uint8Array(1024);
	let hi = 0;
	for (const c of m.channels) {
		if (c.number && c.w2sys >= 0 && c.w2sys < sys.length) {
			map[c.number - 1] = c.w2sys + 1;
			hi = Math.max(hi, c.number);
		}
	}
	const links = [];
	for (const c of m.channels) {
		if (c.number && c.w2link?.number) links.push(c.number & 0xFF, c.number >> 8, c.w2link.number & 0xFF, c.w2link.number >> 8);
	}
	put(b, KEY_SYSTEMS, sys.length ? Uint8Array.from(s) : null);
	put(b, KEY_SYSMAP, hi ? map.slice(0, hi) : null);
	put(b, KEY_LINKS, links.length ? Uint8Array.from(links) : null);
	const scan = sys.map((x) => (x.rxList && (m.rxLists ?? []).includes(x.rxList) ? x.rxList.number || 0 : 0));
	const last = scan.reduce((n, v, i) => (v ? i + 1 : n), 0);
	put(b, KEY_SCANLISTS, last ? Uint8Array.from(scan.slice(0, last)) : null);
	const bw = sys.map((x) => (x.bw === 12.5 ? 1 : x.bw === 25 ? 2 : 0));
	const bl = bw.reduce((n, v, i) => (v ? i + 1 : n), 0);
	put(b, KEY_BW, bl ? Uint8Array.from(bw.slice(0, bl)) : null);
}
