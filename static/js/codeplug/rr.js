// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 17): RadioReference tables into the codeplug. Two sources, the same rows:
//   - a table copied from a RadioReference page and pasted (the browser copies it as tab-separated lines; a section's
//     heading, "2m Ham", is a line of its own before the table's header row)
//   - a CSV file, the database's own download or a spreadsheet saved from a copy
// Conventional frequency tables (Frequency, Input, Tone, Tone In, Alpha Tag, Description, Mode, Tag) become channels,
// one zone per section (or per Agency/Category column); talkgroup tables (DEC, Alpha Tag, Mode) become group contacts,
// and talkgroup channels of a trunked system when one is given. Nothing is replaced: the rows are added.
//
// Transmit: an imported channel is receive only unless RadioReference tags it amateur (Ham), it is in an amateur band,
// outside 420-430 MHz (land mobile near the Canadian border), and the caller allows that; anything else is a scanner
// entry until its owner says otherwise.
//
// A whole P25 trunked system page (parseRrSystem, importRrSystem): its identity (System ID, WACN, NAC), sites and
// control channels make a trunked system, and its talkgroup tables that system's receive-only talkgroup channels, a
// zone per category. DMR and other trunking are recognized and refused.

import { parse as parseCsv, stringify as toCsv, detect as detectTable, importTable } from "./csv.js?v=fa7e4dbc06";
import { parseTone } from "./fields.js?v=ef48ae02ae";
import { LIMITS } from "./records.js?v=06530d204a";
import { encode, newChannel, newContact, numberAll } from "./model.js?v=82055078ae";
import { decodeArea, KV_HDR, KV_SIZE } from "./kv.js?v=6bc116ec2c";
import { MODE_LIMITS, newSystem, setKind, syncModes } from "./channelmodes.js?v=2bb96c1abe";
import { NAC_ANY } from "./mode_p25.js?v=f8299ef55a";
import { fits, protoFor, SYSTEMS_MAX, TRUNK } from "./kpg.js?v=96deca56fa";

export class RrError extends Error {
	constructor(code, params = {}) {
		super(code);
		this.code = code;
		this.params = params;
	}
}

// Header names, lower case, each column's: RadioReference's page, its CSV download, and the obvious spreadsheet names
const COLS = {
	freq: ["frequency", "frequency output", "output", "freq", "rx freq", "receive frequency"],
	input: ["input", "frequency input", "tx freq", "transmit frequency"],
	tone: ["tone", "pl tone", "ctcss", "pl", "tone out", "rx tone"],
	toneIn: ["tone in", "input tone", "tx tone"],
	alpha: ["alpha tag", "alpha", "name", "channel name"],
	desc: ["description", "desc"],
	mode: ["mode"],
	tag: ["tag", "service tag"],
	category: ["agency/category", "category", "agency", "subcategory"],
	dec: ["dec", "decimal", "tgid", "talkgroup", "tg"],
};
const AMATEUR = [[28e6, 29.7e6], [50e6, 54e6], [144e6, 148e6], [219e6, 225e6], [420e6, 450e6], [902e6, 928e6], [1240e6, 1300e6]];
export const isAmateur = (hz) => AMATEUR.some(([a, b]) => hz >= a && hz <= b);

const clean = (s) => String(s ?? "").replace(/[☰ ]/g, " ").replace(/\s+/g, " ").trim();

// The columns of a header row ({field: index}), or null when the row isn't one
function header(cells) {
	const low = cells.map((c) => clean(c).toLowerCase());
	const map = {};
	for (const [k, names] of Object.entries(COLS)) {
		const i = low.findIndex((c) => names.includes(c));
		if (i >= 0) map[k] = i;
	}
	if (map.freq != null && (map.mode != null || map.alpha != null || map.tone != null)) return { kind: "conv", map };
	if (map.dec != null && (map.alpha != null || map.mode != null)) return { kind: "tg", map };
	return null;
}

// A copied page breaks a talkgroup row where a badge sits in a cell: "218" / "ONLINE\t0da\tD\t…" (a live feed),
// "221\t0dd\tD " / "ENC\tNC LE Ops 1\t…" (encrypted). The rows mended: ONLINE dropped, ENC kept in the mode cell
function joinRows(lines) {
	const out = [];
	for (const l of lines) {
		const n = out.length - 1, prev = out[n];
		if (prev != null && /^\d+\s*$/.test(prev) && /^(ONLINE|OFFLINE)\t/i.test(l)) out[n] = prev.trim() + l.slice(l.indexOf("\t"));
		else if (prev != null && /\t[A-Za-z]{1,2} $/.test(prev) && /^enc\t/i.test(l)) out[n] = prev + l;
		// a DMR row's tone cell on lines of its own: "…\tRM\tCC 1" / "TG 100" / "SL 1\tAlpha tag\t…"
		else if (prev != null && /(?:^|\t)[^\t]*\b(?:CC|TG|SL)\s*(?:\d+|\*)\s*\|?\s*$/i.test(prev) && /^\s*\|?\s*(?:TG|SL|CC)\s*(?:\d+|\*)\s*\|?\s*(?:\t|$)/i.test(l)) out[n] = `${prev.trimEnd()} ${l.trimStart()}`;
		else out.push(l);
	}
	return out;
}

const linesOf = (text) => joinRows(String(text ?? "").replace(/^﻿/, "").split(/\r?\n/));

// Lines of cells: tab-separated when the text has tabs (a paste), else CSV
function rowsOf(text) {
	text = String(text ?? "").replace(/^﻿/, "");
	if (text.includes("\t")) return linesOf(text).map((l) => l.split("\t"));
	return parseCsv(text);
}

// A talkgroup row with no header above it, as the page's newer layout copies (2026-11): DEC, HEX, Mode, Alpha Tag,
// Description, Tag. Read with this column map
const TG_BARE = { dec: 0, mode: 2, alpha: 3, desc: 4, tag: 5 };
const tgBare = (cells) => cells.length >= 5 && /^\d{1,8}$/.test(cells[0]) && /^[0-9a-f]{1,6}$/i.test(cells[1]) &&
	/^[DTA][Ee]?(?: (?:enc|ENC|Enc))?$/.test(cells[2]);

// {kind, sections: [{name, rows: [{...fields}]}]}: the table's rows under the heading they came after. A CSV with a
// category column sorts its rows into sections by it. Throws RrError("not_rr") when no header row is found
export function parseRr(text) {
	const lines = rowsOf(text);
	let head = null, kind = null;
	let heading = "", lastHeading = "", locked = "";
	const sections = [];
	let cur = null;
	for (const raw of lines) {
		const cells = raw.map(clean);
		const filled = cells.filter((c) => c !== "");
		if (!filled.length) continue;
		const h = header(cells);
		if (h) {
			if (kind && h.kind !== kind) continue;	// one kind per import: the first table's
			kind = h.kind;
			head = h.map;
			cur = { name: locked || heading || lastHeading, rows: [] };
			sections.push(cur);
			lastHeading = cur.name;
			heading = locked = "";
			continue;
		}
		// A line of one cell (a section's heading) outside a table, or between two
		if (filled.length === 1 && !/^\d+(\.\d+)?$/.test(filled[0])) {
			// the page's Copy button follows a table's heading: a note after it ("Fire command for interop") isn't one
			if (/^copy$/i.test(filled[0])) {
				locked = heading;
				continue;
			}
			// ... on the heading's own line in the newer layout ("Law Enforcement Copy")
			const named = /^(.*\S)\s+copy$/i.exec(filled[0]);
			if (named) {
				heading = locked = named[1];
				if (cur && cur.rows.length) cur = null;
				continue;
			}
			if (!locked) heading = filled[0];	// the last of several ("Amateur Radio", then "2m Ham") names the section
			if (cur && cur.rows.length) cur = null;
			continue;
		}
		// The newer layout's talkgroup rows come without a header: each table under its heading takes the fixed columns
		if (tgBare(cells) && (kind == null || kind === "tg") && (!head || head === TG_BARE) && !cur) {
			kind = "tg";
			head = TG_BARE;
			cur = { name: locked || heading || lastHeading, rows: [] };
			sections.push(cur);
			lastHeading = cur.name;
			heading = locked = "";
		}
		if (!head) continue;
		const get = (k) => (head[k] != null ? cells[head[k]] ?? "" : "");
		const row = Object.fromEntries(Object.keys(COLS).map((k) => [k, get(k)]));
		if (!cur) {
			cur = { name: heading || lastHeading, rows: [] };
			sections.push(cur);
			heading = "";
		}
		cur.rows.push(row);
	}
	if (!kind) throw new RrError("not_rr");
	// A file with a category column and no headings: a section per category
	let out = sections.filter((s) => s.rows.length);
	if (out.length === 1 && !out[0].name && out[0].rows.some((r) => r.category)) {
		const by = new Map();
		for (const r of out[0].rows) {
			const k = r.category || "";
			if (!by.has(k)) by.set(k, []);
			by.get(k).push(r);
		}
		out = [...by].map(([name, rows]) => ({ name, rows }));
	}
	return { kind, sections: out };
}

// "146.835" (MHz) to Hz; null for anything else
function mhz(s) {
	const m = /^(\d{1,4}(?:\.\d+)?)$/.exec(clean(s));
	if (!m) return null;
	const hz = Math.round(Number(m[1]) * 1e6 / 10) * 10;
	return hz > 1e6 && hz < 1.3e9 ? hz : null;
}

// A conventional DMR row's tone cell, color code, talkgroup and slot in one: "CC 1|TG 100|SL 1", "CC 1 TG * SL *" (any),
// parts left out or in another order. {cc, tg, slot}, each only when given; null for a cell that isn't one
const DMR_PART = /^(CC|COLOR\s*CODE|TG|TGID|TALK\s*GROUP|SL|SLOT|TS|TIME\s*SLOT)\s*[:=]?\s*(\d{1,8}\b|\*|ANY\b)[\s|,;/]*/;
function dmrTone(t) {
	const out = {};
	let parts = 0;
	for (let m; t && (m = DMR_PART.exec(t)); t = t.slice(m[0].length)) {
		parts++;
		if (!/^\d/.test(m[2])) continue;	// any: the channel's default
		const n = Number(m[2]);
		if (/^C/.test(m[1])) {
			if (n <= 15) out.cc = n;
		} else if (/^(TG|TA)/.test(m[1])) {
			if (n >= 1 && n <= 0xFFFFFF) out.tg = n;
		} else if (n === 1 || n === 2) out.slot = n;
	}
	return parts && !t ? out : null;
}

// RadioReference's tone column: {tone (a channel tone), nac, cc, ran}; an empty object for none (CSQ) or one we
// can't read. "114.8 PL", "023 DPL", "D023N", "NAC 293", "293 NAC", "$293", "CC 1", "ColorCode 1", "RAN 5"
export function parseRrTone(s) {
	const t = clean(s).toUpperCase();
	if (!t || t === "CSQ") return {};
	const dmr = dmrTone(t);
	if (dmr) return dmr;
	let m = /^(?:NAC\s*\$?([0-9A-F]{3})|\$?([0-9A-F]{3})\s*NAC|\$([0-9A-F]{3}))$/.exec(t);
	if (m) return { nac: parseInt(m[1] || m[2] || m[3], 16) };
	m = /^(?:CC|COLOR\s*CODE|COLORCODE)\s*(\d{1,2})$/.exec(t);
	if (m && Number(m[1]) <= 15) return { cc: Number(m[1]) };
	m = /^RAN\s*(\d{1,2})$/.exec(t);
	if (m && Number(m[1]) <= 63) return { ran: Number(m[1]) };
	m = /^(\d{2,3}(?:\.\d)?)\s*(?:PL|HZ)?$/.exec(t);
	if (m) {
		const v = parseTone(m[1]);
		return v ? { tone: v } : {};
	}
	m = /^D?([0-7]{3})\s*([NI])?\s*(?:DPL|DCS)?$/.exec(t);
	if (m) return { tone: `D${m[1]}${m[2] === "I" ? "I" : "N"}` };
	return {};
}

// What a mode column means here: {mode: "fm" | "dmr", kind, bw, rate9600} or null for one the radio can't do
export function rrMode(s) {
	const t = clean(s).toUpperCase().replace(/\s+/g, "");
	if (t === "FM" || t === "FMW" || t === "") return { mode: "fm", kind: 0, bw: 25 };
	if (t === "FMN" || t === "NFM") return { mode: "fm", kind: 0, bw: 12.5 };
	if (t === "DMR" || t === "MOTOTRBO") return { mode: "dmr", kind: 0 };
	if (t === "P25" || t === "P25E" || t === "APCO25" || t === "APCO-25") return { mode: "dmr", kind: 2 };
	if (/^NXDN/.test(t)) return { mode: "dmr", kind: 4, rate9600: /96/.test(t) };
	return null;
}

// A talkgroup's mode column: {tdma, enc}. Letters D (digital), T (TDMA: Phase II voice), A (analog), then E encrypted
// or e partly encrypted ("DE", "Te"); the page shows the encryption as a badge instead, ENC or enc ("D ENC")
export function tgMode(s) {
	const t = clean(s), letters = t.split(" ")[0] ?? "";
	const full = /E/.test(letters.slice(1)) || letters === "E" || /\b(?:ENC|Enc)\b/.test(t);
	const part = !full && (/e/.test(letters.slice(1)) || /\benc\b/.test(t));
	return { tdma: /^T/i.test(letters), enc: full ? 2 : part ? 1 : 0 };
}

const shorten = (s, n) => (s.length > n ? s.slice(0, n) : s);

// Counts of what a parse would make, for the dialog's preview. A talkgroup table's also counts its encrypted
// (encrypted, and skipped with opts.skipEncrypted), partly encrypted and Phase II talkgroups
export function previewRr(p, opts = {}) {
	let rows = 0, skipped = 0, encrypted = 0, partial = 0, phase2 = 0, sections = 0;
	for (const s of p.sections) {
		const before = rows;
		for (const r of s.rows) {
			if (opts.skipDeprecated !== false && /deprecated/i.test(r.tag)) {
				skipped++;
				continue;
			}
			if (p.kind === "tg") {
				const md = tgMode(r.mode);
				if (md.enc === 2) encrypted++;
				if (md.enc === 1) partial++;
				if (md.enc === 2 && opts.skipEncrypted) continue;
				if (md.tdma) phase2++;
			}
			rows++;
		}
		if (rows > before) sections++;	// a section all of whose rows are skipped makes no zone
	}
	return { kind: p.kind, sections, rows, skipped, encrypted, partial, phase2 };
}

// Add a parse to the model. opts: {skipDeprecated (true), hamTx (true: amateur channels may transmit), zones (true:
// a zone per section), zoneName (one zone's name, and the stem of a section without one), trunk (a KPG system index of
// a trunked system: talkgroups become its channels, a zone per section), skipEncrypted (false: encrypted talkgroups
// are added, and counted)}. Returns {counts, notes: [{code, n}]}
export function importRr(m, p, opts = {}) {
	const o = { skipDeprecated: true, hamTx: true, zones: true, zoneName: "RadioReference", trunk: -1, skipEncrypted: false, ...opts };
	const notes = new Map();
	const note = (code, n = 1) => notes.set(code, (notes.get(code) ?? 0) + n);
	const result = (counts) => ({ counts, notes: [...notes].map(([code, n]) => ({ code, n })) });
	m.w2systems ??= [];
	if (p.kind === "tg") return result(importTalkgroups(m, p, o, note));

	const fresh = [];
	// a DMR row's talkgroup: the contact of that number, else a new one with the row's name
	const groupFor = (id, name) => {
		let g = [...m.contacts, ...fresh].find((x) => x.type === "group" && x.id === id && !x.trunk && ["any", "dmr"].includes(x.mode ?? "any"));
		if (!g) {
			if (m.contacts.length + fresh.length >= LIMITS.contacts) {
				note("too_many_contacts");
				return null;
			}
			g = newContact({ name, id, type: "group" });
			fresh.push(g);
		}
		return g;
	};
	const made = [];	// [{section, c}]
	for (const s of p.sections) {
		for (const r of s.rows) {
			if (o.skipDeprecated && /deprecated/i.test(r.tag)) {
				note("deprecated");
				continue;
			}
			const rx = mhz(r.freq);
			if (!rx) {
				note("bad_frequency");
				continue;
			}
			const md = rrMode(r.mode);
			if (!md) {
				note("mode_unsupported");
				continue;
			}
			if (m.channels.length + made.length >= LIMITS.channels) {
				note("too_many_channels");
				break;
			}
			const tx = mhz(r.input) || rx;
			const out = parseRrTone(r.tone), inp = r.toneIn ? parseRrTone(r.toneIn) : out;
			// W2WFP (w2wfp.md 17): transmit only where RadioReference itself says amateur, never on the frequency alone,
			// and never 420-430 MHz, land mobile near the Canadian border (Line A)
			const lineA = (hz) => hz >= 420e6 && hz < 430e6;
			const ham = /\bham\b|amateur/i.test(r.tag) && isAmateur(rx) && isAmateur(tx) && !lineA(rx) && !lineA(tx);
			let name = r.alpha || r.desc || (rx / 1e6).toFixed(4);
			if (name.length > LIMITS.name) {
				name = shorten(name, LIMITS.name);
				note("shortened");
			}
			const c = newChannel({ name, rxHz: rx, txHz: tx, mode: md.mode, bw: md.bw ?? 12.5, power: 0, rxOnly: !(o.hamTx && ham) });
			if (md.kind === 0 && md.mode === "fm") {
				c.rxTone = out.tone ?? "";
				c.txTone = inp.tone ?? "";
			} else if (md.kind === 0) {
				c.colorCode = out.cc ?? inp.cc ?? 1;
				c.timeslot = out.slot ?? inp.slot ?? 1;
				const tg = out.tg ?? inp.tg;
				if (tg != null) c.contact = groupFor(tg, name);
			} else {
				setKind(m, c, md.kind);
				c.tagTx = !c.rxOnly;
				if (md.kind === 2) {
					const nac = out.nac ?? inp.nac;
					c.params = { ...c.params, rxNac: nac ?? NAC_ANY, txNac: (inp.nac ?? out.nac) ?? c.params.txNac };
				} else if (md.kind === 4) {
					const ran = out.ran ?? inp.ran;
					c.params = { ...c.params, rate9600: !!md.rate9600, ...(ran != null ? { rxRan: ran, txRan: ran } : {}) };
				}
			}
			if (!o.hamTx || !ham) note("receive_only");
			made.push({ section: s.name, c });
		}
	}
	if (!made.length) throw new RrError("empty", { notes: [...notes].map(([code, n]) => ({ code, n })) });
	m.contacts.push(...fresh);
	for (const { c } of made) m.channels.push(c);
	placeSystems(m, made.map((x) => x.c), o);
	syncModes(m);
	numberAll(m);

	const zones = makeZones(m, made, o, note);
	numberAll(m);
	return result({ channels: made.length, zones, contacts: fresh.length });
}

// Zones for new channels ([{section, c}]): one per section (split at 80 channels), or one. With o.mergeZones a zone of
// the section's name takes them first (a system imported again adds to its zones). Returns how many were made
function makeZones(m, made, o, note) {
	const groups = new Map();
	for (const { section, c } of made) {
		const k = o.zones ? section || o.zoneName : o.zoneName;
		if (!groups.has(k)) groups.set(k, []);
		groups.get(k).push(c);
	}
	let zones = 0;
	for (const [name, all] of groups) {
		let list = all, first = 1;
		const have = o.mergeZones ? m.zones.find((z) => z.name === shorten(name || o.zoneName, LIMITS.name)) : null;
		if (have) {
			const n = Math.max(0, LIMITS.zoneChannels - have.channels.length);
			have.channels.push(...list.slice(0, n));
			list = list.slice(n);
			first = 2;
		}
		for (let i = 0; i < list.length; i += LIMITS.zoneChannels) {
			if (m.zones.length >= LIMITS.zones) {
				note("too_many_zones");
				return zones;
			}
			const n = i / LIMITS.zoneChannels + first, suffix = n > 1 ? ` ${n}` : "";
			m.zones.push({ name: shorten(name || o.zoneName, LIMITS.name - suffix.length) + suffix, channels: list.slice(i, i + LIMITS.zoneChannels), slot: null });
			zones++;
		}
	}
	return zones;
}

// The new channels into one KPG system (w2wfp.md 17): the table's protocol, or mixed when it has more than one digital
// mode. Named for the zone name given ("Erie County"), else "RR <protocol>"; a conventional system of that name takes
// them, made mixed when they don't all fit it
function placeSystems(m, list, o) {
	const sys = m.w2systems;
	const STEM = { fm: "RR FM", dmr: "RR DMR", nxdn: "RR NXDN", p25: "RR P25", mixed: "RR Mixed" };
	// A county's page lists DMR, NXDN and P25 side by side; a system per protocol scattered one table over several
	const digital = new Set(list.map(protoFor).filter((p) => p !== "fm"));
	const proto = digital.size > 1 ? "mixed" : digital.size ? [...digital][0] : "fm";
	const given = o.zoneName && o.zoneName !== "RadioReference" ? shorten(o.zoneName, 16) : "";
	const name = given || STEM[proto];
	let i = sys.findIndex((s) => s.name === name && !TRUNK[s.proto] && (given || s.proto === proto));
	if (i < 0) {
		if (sys.length >= SYSTEMS_MAX) return;
		sys.push({ name, proto, squelch: null, tot: null, bw: null, rxList: null });
		i = sys.length - 1;
	} else if (!list.every((c) => fits(sys[i], c))) sys[i].proto = "mixed";
	for (const c of list) c.w2sys = i;
}

function importTalkgroups(m, p, o, note) {
	const s = m.w2systems[o.trunk];
	const tr = s && TRUNK[s.proto] && s.trunk ? s : null;
	let contacts = 0, full = false;
	const fresh = [];	// the contacts made here
	const made = [];	// [{section, c}]
	for (const sec of p.sections) {
		for (const r of sec.rows) {
			if (full) break;
			if (o.skipDeprecated && /deprecated/i.test(r.tag)) {
				note("deprecated");
				continue;
			}
			const id = Number(clean(r.dec));
			if (!Number.isInteger(id) || id <= 0 || id > 0xFFFFFF) {
				note("bad_talkgroup");
				continue;
			}
			// encrypted talkgroups are heard as silence; a partly encrypted one only when it is
			const md = tgMode(r.mode);
			if (md.enc === 2 && o.skipEncrypted) {
				note("encrypted_skipped");
				continue;
			}
			if (md.enc === 2) note("encrypted");
			if (md.enc === 1) note("partly_encrypted");
			if (md.tdma) note("phase2");
			const name = shorten(r.alpha || r.desc || `TG ${id}`, LIMITS.name);
			// W2WFP (w2wfp.md 20): the group of this mode, or one of any mode; a new one gets the import's mode
			const cm = o.contactMode ?? "any";
			// W2WFP (w2wfp.md 28): a trunked system's talkgroups are its own contacts, apart from conventional ones
			const own = tr ? s.trunk : null;
			let g = m.contacts.find((x) => x.type === "group" && x.id === id && (x.trunk ?? null) === own &&
				((x.mode ?? "any") === cm || (x.mode ?? "any") === "any"));
			if (!g) {
				if (m.contacts.length >= LIMITS.contacts) {
					note("too_many_contacts");
					full = true;
					break;
				}
				g = newContact({ name, id, type: "group", ...(cm !== "any" ? { mode: cm } : {}), ...(own ? { trunk: own } : {}) });
				m.contacts.push(g);
				contacts++;
				fresh.push(g);
			}
			if (!tr || o.tgChannels === false) continue;
			if (m.channels.some((c) => c.w2sys === o.trunk && c.contact === g)) continue;
			if (m.channels.length >= LIMITS.channels) {
				note("too_many_channels");
				full = true;
				break;
			}
			const c = newChannel({ name, w2sys: o.trunk });
			setKind(m, c, TRUNK[s.proto].kind);
			c.tagTx = false;	// a scanner's talkgroup listens until its owner says otherwise
			c.system = s.trunk;
			c.contact = g;
			m.channels.push(c);
			made.push({ section: sec.name, c });
		}
	}
	if (!contacts && !made.length) throw new RrError("empty", { notes: [] });
	syncModes(m);
	numberAll(m);
	const zones = made.length && !o.deferZones ? makeZones(m, made, o, note) : 0;
	numberAll(m);
	return { channels: made.length, zones, contacts, made, fresh };
}

// The settings area (kv.js) holds the trunked system's sites and control channels and a record per talkgroup channel.
// What a save would use of it (null: more than it holds, the save would fail), and the most it holds
const AREA_MAX = KV_SIZE - KV_HDR;
function areaUse(m) {
	try {
		return decodeArea(encode(m).bytes).entries.reduce((n, e) => n + 4 + e.value.length, 0);
	} catch (e) {
		if (e instanceof RangeError) return null;
		throw e;
	}
}
// About what a site, a control channel and a talkgroup channel take of it (measured), to share it out before trying
const COST = { site: 28, control: 18, tg: 11 };

// The most of n things (0..n) for which fits() holds, keep(k) having left the first k: a binary search, a save each try
function keepMost(n, keep, fits) {
	let lo = 0, hi = n;
	while (lo < hi) {
		const mid = (lo + hi + 1) >> 1;
		keep(mid);
		if (fits()) lo = mid;
		else hi = mid - 1;
	}
	keep(lo);
	return lo;
}

// --- A trunked system's page ---

// The info block's labels (lower case, without the colon) and what they are
const INFO = { "system name": "name", location: "location", county: "county", "system type": "type", "system voice": "voice",
	"system id": "id", sysid: "sysid", wacn: "wacn", nac: "nac" };
// A frequency of the sites table: "851.0125", a control channel "851.0125c" (the older page) or "851.0125 CTRL"
const FREQ = /^(\d{2,4}\.\d{1,6})\s*(c|ctrl)?$/i;
const hexIn = (s, re, max) => {
	const x = re.exec(clean(s));
	const v = x ? parseInt(x[1], 16) : NaN;
	return v >= 0 && v <= max ? v : null;
};
// "002 (2)", "1 (1)", "001": the number before the hex in brackets
const numIn = (s) => {
	const x = /^(\d{1,4})\b/.exec(clean(s));
	return x ? Number(x[1]) : null;
};

// DMR's trunking (Tier III, Capacity Max, Connect Plus, Capacity Plus): "dmr"; P25 by its system type: "p25"; the rest
// (Motorola Type II, EDACS, LTR, NXDN): "other". A Type II system with P25 voice is still Type II: the type decides
function trunkProto(type, voice) {
	if (/\bDMR\b|capacity\s*(max|plus)|connect\s*plus|linked\s*capacity|tier\s*(3|iii)\b|\bTRBO\b/i.test(`${type} ${voice}`)) return "dmr";
	if (/project\s*25|\bP25\b|APCO[- ]?25/i.test(type)) return "p25";
	return "other";
}

// A RadioReference trunked system page, copied whole (Ctrl+A, Ctrl+C): {name, location, type, proto ("p25", "dmr",
// "other"), phase2, wacn, sysid, ccNac (null: any), nacs (how many site NACs differ), sites: [{rfss, site, name, nac,
// freqs: [{hz, ctl}], marked, control: [hz]}], talkgroups (parseRr's, or null)}. Null when the text has no info block
// with a System Type: not a system page
export function parseRrSystem(text) {
	const lines = linesOf(text).map((l) => l.split("\t").map(clean));
	const filled = (j) => lines[j].filter((c) => c !== "");
	let tgAt = lines.findIndex((l) => header(l)?.kind === "tg");
	if (tgAt < 0) tgAt = lines.length;
	// The info block: "Label:\tValue", or the value on the next line
	const info = {};
	let after = -1;
	for (let i = 0; i < tgAt; i++) {
		const cells = filled(i);
		const x = cells.length ? /^([A-Za-z ]+):\s*(.*)$/.exec(cells[0]) : null;
		const k = x && INFO[x[1].trim().toLowerCase()];
		if (!k || info[k] != null) continue;
		let v = [x[2], ...cells.slice(1)].filter(Boolean).join(" ");
		if (!v) {
			let j = i + 1;
			while (j < tgAt && !filled(j).length) j++;
			if (j < tgAt && !/^[A-Za-z ]+:/.test(filled(j)[0])) {
				v = filled(j).join(" ");
				i = j;
			}
		}
		info[k] = v;
		after = i;
	}
	// The sites table copied by itself, without the page's top: its RFSS column (or card) is P25's alone, so the type is
	// known. The system's IDs aren't in it: any
	const bare = !info.type && lines.slice(0, tgAt).some((l, i) => {
		const low = l.map((c) => c.toLowerCase());
		return (low.includes("rfss") && low.includes("site") && low.some((c) => /^freq/.test(c))) ||
			(/^RFSS\s+\d+/i.test(l.find((c) => c !== "") ?? "") && lines.slice(i + 1, tgAt).some((x) => x.some((c) => FREQ.test(c))));
	});
	if (!info.type && !bare) return null;
	if (bare) {
		info.type = "Project 25";
		after = -1;
	}

	// The sites: a table (RFSS, Site, NAC, Name, County, Frequencies) or one site's card ("RFSS 1", "SITE 001", "NAC
	// 2A3"); each frequency on a line of its own, a control channel's followed by "CTRL", or in the row's cells
	const sites = [];
	let cur = null, cols = null, rfss = null, pageNac = null;
	const site = (s) => sites.push((cur = { rfss: null, site: null, name: "", nac: null, freqs: [], ...s }));
	const freq = (s) => {
		const f = FREQ.exec(s), hz = f ? mhz(f[1]) : null;
		if (!hz) return false;
		if (!cur) site({});
		const have = cur.freqs.find((x) => x.hz === hz);
		if (have) have.ctl ||= !!f[2];
		else cur.freqs.push({ hz, ctl: !!f[2] });
		return true;
	};
	for (let j = after + 1; j < tgAt; j++) {
		const cells = lines[j], one = filled(j);
		if (!one.length) continue;
		const low = cells.map((c) => c.toLowerCase());
		if (one.length >= 3 && low.includes("site") && low.some((c) => /^freq/.test(c))) {
			const at = (n) => low.indexOf(n);
			cols = { rfss: at("rfss"), site: at("site"), nac: at("nac"), name: at("name"), freq: low.findIndex((c) => /^freq/.test(c)) };
			continue;
		}
		if (one.length === 1) {
			const t = one[0];
			let x;
			if (/^ctrl$/i.test(t)) {
				const last = cur?.freqs[cur.freqs.length - 1];
				if (last) last.ctl = true;
			} else if (freq(t)) {
				// a frequency
			} else if ((x = /^RFSS\s+(\d+)/i.exec(t))) {
				rfss = Number(x[1]);
			} else if ((x = /^SITE\s+(\d+)/i.exec(t))) {
				site({ rfss, site: Number(x[1]) });
			} else if ((x = /^NAC\s*:?\s*([0-9A-F]{3})$/i.exec(t))) {
				if (cur) cur.nac = parseInt(x[1], 16);
				else pageNac = parseInt(x[1], 16);
			}
			continue;	// the rest: a channel number, "8 FREQS · 2 CONTROL", the page's buttons
		}
		if (cols && cols.site >= 0 && numIn(cells[cols.site]) != null) {
			site({
				rfss: cols.rfss >= 0 ? numIn(cells[cols.rfss]) : null, site: numIn(cells[cols.site]),
				nac: cols.nac >= 0 ? hexIn(cells[cols.nac], /^([0-9A-F]{3})$/i, 0xFFF) : null, name: cols.name >= 0 ? cells[cols.name] : "",
			});
			for (const c of cells.slice(Math.max(cols.freq, 0))) freq(c);
		} else if (cols && cur) {
			for (const c of cells) freq(c);	// an older table's next line of the same site's frequencies
		}
	}
	// A site with marked control channels: those; without: all its frequencies, for the radio to hunt through
	for (const s of sites) {
		s.marked = s.freqs.some((f) => f.ctl);
		s.control = s.freqs.filter((f) => !s.marked || f.ctl).map((f) => f.hz);
	}

	// The identity: each on a line of its own ("WACN:\tBEE00"), or together ("System ID:\tSysid: 1A2 WACN: BEE00")
	const ids = [info.id, info.sysid, info.wacn, info.nac].filter(Boolean).join(" ");
	const own = (k, digits, max) => hexIn(info[k], new RegExp(`^\\$?(?:0x)?([0-9A-F]{${digits}})\\b`, "i"), max);
	const nacs = new Set(sites.map((s) => s.nac).filter((v) => v != null));
	const nac = own("nac", 3, 0xFFF) ?? hexIn(ids, /\bNAC\s*:?\s*([0-9A-F]{3})\b/i, 0xFFF) ?? pageNac;
	let talkgroups = null;
	try {
		const p = parseRr(text);
		if (p.kind === "tg") talkgroups = p;
	} catch (e) {
		if (!(e instanceof RrError)) throw e;
	}
	return {
		partial: bare,	// the sites only: no name or IDs
		name: info.name ?? "", location: info.location ?? "", type: info.type, proto: trunkProto(info.type, info.voice ?? ""),
		phase2: /phase\s*(ii|2)\b/i.test(info.type),
		wacn: own("wacn", 5, 0xFFFFF) ?? hexIn(ids, /\bWACN\s*:?\s*([0-9A-F]{5})\b/i, 0xFFFFF),
		sysid: own("sysid", "1,3", 0xFFF) ?? hexIn(ids, /\bSysid\s*:?\s*([0-9A-F]{1,3})\b/i, 0xFFF) ?? hexIn(info.id, /^([0-9A-F]{1,3})$/i, 0xFFF),
		// one NAC for the system's control channels: the sites' when they agree, else any
		ccNac: nacs.size === 1 ? [...nacs][0] : nacs.size ? null : nac,
		nacs: nacs.size, sites, talkgroups,
	};
}

// A system's name in the radio's 16 characters: before a colon ("Ohio MARCS-IP: Multi-Agency…"), without a trailing
// "System", cut at a word ("Lake County Public Safety System": "Lake County")
export function systemName(s) {
	let n = clean(s).split(":")[0].replace(/\s+(trunking\s+|trunked\s+)?(radio\s+)?system$/i, "").trim() || "RR P25";
	if (n.length > LIMITS.name) {
		const cut = n.slice(0, LIMITS.name + 1).lastIndexOf(" ");
		n = (cut >= 4 ? n.slice(0, cut) : n.slice(0, LIMITS.name)).trim();
	}
	return n;
}

// Counts of what importRrSystem would make, for the dialog's preview (opts as importRrSystem's)
export function previewRrSystem(sp, opts = {}) {
	const live = sp.sites.filter((s) => s.control.length);
	const tg = sp.talkgroups ? previewRr(sp.talkgroups, { skipEncrypted: true, ...opts }) : { rows: 0, sections: 0, encrypted: 0, partial: 0, phase2: 0, skipped: 0 };
	const controls = live.reduce((n, s) => n + s.control.length, 0);
	return {
		sites: live.length, controls, unmarked: live.filter((s) => !s.marked).length,
		talkgroups: tg.rows, categories: tg.sections, encrypted: tg.encrypted, partial: tg.partial, phase2: tg.phase2, deprecated: tg.skipped,
		// about whether all of it fits the radio's settings area (an empty codeplug's): else the import says what it left out
		fits: live.length * COST.site + controls * COST.control + tg.rows * COST.tg <= AREA_MAX,
	};
}

// A system page into the model: the KPG system (p25t) and the trunked system behind it, made or, when one with the
// same WACN and System ID (else name) is there, updated: its identity, and its sites and control channels replaced (a
// band plan and other entries kept). The talkgroups become its receive-only channels, a zone per category. opts:
// {skipDeprecated (true), skipEncrypted (true), zones (true), name (for sites pasted alone)}. Returns importRr's {counts (+ sites, controls, system),
// notes}; throws RrError("trunk_dmr" / "trunk_other") for a system that isn't P25
export function importRrSystem(m, sp, opts = {}) {
	if (sp.proto !== "p25") throw new RrError(sp.proto === "dmr" ? "trunk_dmr" : "trunk_other");
	m.w2systems ??= [];
	// Sites pasted alone: the name typed in the dialog, a system of that name getting them; none typed: a new system
	const typed = opts.name && opts.name !== "RadioReference" ? opts.name : "";
	let name = systemName(sp.partial ? typed : sp.name);
	if (sp.partial && !typed) {
		const stem = name;
		for (let n = 2; m.w2systems.some((s) => s.name === name); n++) name = `${stem} ${n}`;
	}
	const o = { skipDeprecated: true, skipEncrypted: true, zones: true, zoneName: name, mergeZones: true, ...opts };
	const notes = new Map();
	const note = (code, n = 1) => notes.set(code, (notes.get(code) ?? 0) + n);
	m.systems ??= [];
	const same = (s) => s.proto === "p25t" && s.trunk && m.systems.includes(s.trunk) &&
		(sp.wacn != null && sp.sysid != null ? s.trunk.fields?.wacn === sp.wacn && s.trunk.fields?.sysid === sp.sysid : s.name === name);
	let k = m.w2systems.findIndex(same);
	if (k < 0) {
		if (m.w2systems.length >= SYSTEMS_MAX || m.systems.length >= MODE_LIMITS.systems) throw new RrError("too_many_systems");
		const x = newSystem(m, TRUNK.p25t.type, name);	// listen only (the type's default): never transmit from an import
		m.systems.push(x);
		numberAll(m);
		m.w2systems.push({ name, proto: "p25t", squelch: null, tot: null, bw: null, rxList: null, trunk: x });
		k = m.w2systems.length - 1;
	} else {
		note("updated");
	}
	const x = m.w2systems[k].trunk;
	Object.assign(x.fields, { wacn: sp.wacn ?? x.fields.wacn, sysid: sp.sysid ?? x.fields.sysid,
		ccNac: sp.partial ? sp.ccNac ?? x.fields.ccNac : sp.ccNac });

	// Sites and control channels, as many as the radio's mode entries hold (all systems share them), and of the
	// settings area at most half when the talkgroups need the rest: a statewide system's hundreds of sites would
	// leave no room for a talkgroup
	const kept = x.entries.filter((e) => e.cls !== 1 && !(e.cls === 0 && e.control));
	x.entries = kept;
	const free = AREA_MAX - (areaUse(m) ?? AREA_MAX);
	const tgWant = sp.talkgroups ? previewRr(sp.talkgroups, o).rows : 0;
	const siteRoom = Math.max(free / 2, free - tgWant * COST.tg);
	let room = MODE_LIMITS.entries - kept.length - m.systems.reduce((n, y) => n + (y === x ? 0 : y.entries.length), 0);
	const bySite = [];	// each site's entries
	let cost = 0, left = 0;
	for (const s of sp.sites) {
		if (!s.control.length) continue;
		// a site's number on the radio is its group: the classes allow 0 to 254
		const more = COST.site + s.control.length * COST.control;
		if (bySite.length > 254 || 1 + s.control.length > room || cost + more > siteRoom) {
			left++;
			continue;
		}
		const group = bySite.length, byte = (v) => (v != null && v <= 254 ? v : null);
		bySite.push([{ cls: 1, group, control: false, flags: 0, rxHz: 0, txHz: 0, rfss: byte(s.rfss), site: byte(s.site), raw: null, marked: s.marked },
			...s.control.map((hz) => ({ cls: 0, group, control: true, flags: 0, iden: 0, chanNo: 0, rxHz: hz, txHz: 0, raw: null }))]);
		room -= 1 + s.control.length;
		cost += more;
	}
	const useSites = (n) => {
		x.entries = [...bySite.slice(0, n).flat(), ...kept];
	};
	useSites(bySite.length);
	if (sp.phase2) note("phase2_system");

	let tg = { channels: 0, zones: 0, contacts: 0, made: [] };
	if (sp.talkgroups) {
		try {
			tg = importTalkgroups(m, sp.talkgroups, { ...o, trunk: k, deferZones: true, contactMode: "p25" }, note);
		} catch (e) {
			if (!(e instanceof RrError)) throw e;	// none left to add: the system alone
		}
	}
	// What doesn't fit the settings area after all (the estimate was off, or it was nearly full): the last
	// talkgroups out first, then the last sites
	let sites = bySite.length, made = tg.made;
	if (areaUse(m) == null) {
		const all = m.channels.slice(), ours = made;
		const n = keepMost(ours.length, (k2) => {
			const gone = new Set(ours.slice(k2).map((x2) => x2.c));
			m.channels = all.filter((c) => !gone.has(c));
		}, () => areaUse(m) != null);
		if (n < ours.length) note("area_full", ours.length - n);
		made = ours.slice(0, n);
		if (!n) {
			sites = keepMost(bySite.length, useSites, () => areaUse(m) != null);
			left += bySite.length - sites;
		}
		// the talkgroups left out take their new contacts with them
		const used = new Set(m.channels.map((c) => c.contact));
		const drop = new Set((tg.fresh ?? []).filter((g) => !used.has(g)));
		m.contacts = m.contacts.filter((g) => !drop.has(g));
		tg.contacts -= drop.size;
		if (drop.size) notes.delete("too_many_contacts");	// the settings area ran out first: that's the note
	}
	if (left) note("too_many_sites", left);
	if (!sites) note("no_sites");
	const unmarked = bySite.slice(0, sites).filter((e) => !e[0].marked).length;
	if (unmarked) note("unmarked", unmarked);
	for (const e of x.entries) delete e.marked;
	const zones = made.length ? makeZones(m, made, o, note) : 0;
	syncModes(m);
	numberAll(m);
	const controls = x.entries.filter((e) => e.cls === 0 && e.control).length;
	return {
		counts: { channels: made.length, zones, contacts: tg.contacts, sites, controls, system: m.w2systems[k].name },
		notes: [...notes].map(([code, n]) => ({ code, n })),
	};
}

// --- The EZ Importer's spreadsheets (w2wfp.md 17.2) ---

// A spreadsheet saved as CSV (or copied from one) with the editor's own channel or contact columns (csv.js): {kind:
// "sheet", table, text, rows}, or null. Added to what is there, never replacing a table as Open File's CSV does
export function parseSheet(text) {
	text = String(text ?? "").replace(/^\uFEFF/, "");
	if (!text.trim()) return null;
	const table = detectTable(text);
	if (table !== "channels" && table !== "contacts") return null;
	const rows = parseCsv(text).slice(1).filter((r) => r.some((v) => String(v).trim())).length;
	return rows ? { kind: "sheet", table, text, rows } : null;
}

const norm = (s) => clean(s).toLowerCase().replace(/\s*\(.*\)$/, "");
const colOf = (head, names) => head.findIndex((c) => names.includes(norm(c)));
const SHEET = {
	contact: ["tx contact", "contact"],
	tg: ["talkgroup", "talkgroup id", "tg", "tg id", "tgid", "dec", "contact id"],
	zone: ["zone", "zone name"],
	rxOnly: ["rx only"],
	name: ["name", "channel name", "channel"],
};

export function importSheet(m, sp, opts = {}) {
	const o = { zones: true, zoneName: "Spreadsheet", ...opts };
	const notes = new Map();
	const note = (code, n = 1) => notes.set(code, (notes.get(code) ?? 0) + n);
	const result = (counts) => ({ counts, notes: [...notes].map(([code, n]) => ({ code, n })) });
	m.w2systems ??= [];
	if (sp.table === "contacts") {
		const tmp = { ...m, contacts: [] };
		const r = importTable(tmp, sp.text, "contacts");
		if (r.problems.length) note("sheet_problem", r.problems.length);
		let add = tmp.contacts.filter((c) => !m.contacts.some((x) => x.id === c.id && x.type === c.type));
		if (add.length < tmp.contacts.length) note("duplicate", tmp.contacts.length - add.length);
		const room = LIMITS.contacts - m.contacts.length;
		if (add.length > room) {
			note("too_many_contacts");
			add = add.slice(0, Math.max(0, room));
		}
		if (!add.length) throw new RrError("empty", { notes: [...notes].map(([code, n]) => ({ code, n })) });
		for (const c of add) c.number = null;
		m.contacts.push(...add);
		numberAll(m);
		return result({ channels: 0, zones: 0, contacts: add.length });
	}

	// Channels. A talkgroup column (or a TX Contact named "TG 5000") names a group the codeplug may not have yet: made
	// first, so the channel finds it
	const rows = parseCsv(sp.text);
	const head = rows[0] ?? [];
	let ci = colOf(head, SHEET.contact);
	const ti = colOf(head, SHEET.tg), zi = colOf(head, SHEET.zone), ri = colOf(head, SHEET.rxOnly), ni = colOf(head, SHEET.name);
	if (ci < 0 && ti >= 0) {
		ci = head.length;
		head.push("TX Contact");
	}
	let made = 0;
	const groupFor = (id, name) => {
		let g = m.contacts.find((x) => x.type === "group" && x.id === id);
		if (!g && m.contacts.length < LIMITS.contacts) {
			g = newContact({ name: shorten(name || `TG ${id}`, LIMITS.name), id, type: "group" });
			m.contacts.push(g);
			made++;
		}
		return g;
	};
	for (const r of rows.slice(1)) {
		if (ci < 0) break;
		const named = clean(r[ci] ?? "");
		const tg = ti >= 0 ? Number(clean(r[ti] ?? "")) : NaN;
		let g = null;
		if (Number.isInteger(tg) && tg > 0 && tg <= 0xFFFFFF) g = groupFor(tg, named);
		else if (named && !m.contacts.some((x) => x.name === named)) {
			const n = /^tg\s*(\d{1,8})$/i.exec(named);
			if (n) g = groupFor(Number(n[1]), named);
		}
		if (g) {
			numberAll(m);
			r[ci] = `#${g.number}`;
		}
	}
	const tmp = { ...m, channels: [] };
	const r = importTable(tmp, toCsv(rows), "channels");
	if (r.problems.length) note("sheet_problem", r.problems.length);
	let list = tmp.channels;
	const room = LIMITS.channels - m.channels.length;
	if (list.length > room) {
		note("too_many_channels");
		list = list.slice(0, Math.max(0, room));
	}
	if (!list.length) throw new RrError("empty", { notes: [...notes].map(([code, n]) => ({ code, n })) });
	// Transmit as the sheet's own RX Only column says; a sheet without one comes in receive only, as a RadioReference
	// table does
	const zoneOf = new Map();
	for (const row of rows.slice(1)) if (ni >= 0 && zi >= 0) zoneOf.set(clean(row[ni] ?? ""), clean(row[zi] ?? ""));
	const out = [];
	for (const c of list) {
		c.number = null;
		c.w2sys = -1;
		c.w2link = null;
		if (ri < 0) {
			c.rxOnly = true;
			note("receive_only");
		}
		m.channels.push(c);
		out.push({ section: zoneOf.get(c.name) || "", c });
	}
	placeSystems(m, list, o);
	syncModes(m);
	numberAll(m);
	const zones = makeZones(m, out, { ...o, zones: o.zones && zi >= 0 }, note);
	numberAll(m);
	return result({ channels: list.length, zones, contacts: made });
}

