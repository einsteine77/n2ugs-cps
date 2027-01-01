// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 17), N2UGS: RadioReference's conventional frequencies into the codeplug, and what the trunked
// systems (rrsystem.js) share with them: names, zones, and how full the settings area is. The records come from the
// API (sources/radioreference.js); each group of frequencies becomes a zone. Nothing is replaced: channels are added.
//
// Transmit: an imported channel is receive only unless RadioReference tags it amateur (Ham), it is in an amateur band,
// outside 420-430 MHz (land mobile near the Canadian border), and the caller allows that; anything else is a scanner
// entry until its owner says otherwise.

import { parseTone } from "./fields.js?v=bf17be22b4";
import { LIMITS } from "./records.js?v=35cfc1ecc9";
import { encode, newChannel, newContact, numberAll } from "./model.js?v=8e54b41c33";
import { decodeArea, KV_HDR, KV_SIZE } from "./kv.js?v=c53c22b580";
import { setKind, syncModes } from "./channelmodes.js?v=f2a90a5c1f";
import { NAC_ANY } from "./mode_p25.js?v=f3cc8473fb";
import { fits, protoFor, SYSTEMS_MAX, TRUNK } from "./kpg.js?v=90c7db6472";

const AMATEUR = [[28e6, 29.7e6], [50e6, 54e6], [144e6, 148e6], [219e6, 225e6], [420e6, 450e6], [902e6, 928e6], [1240e6, 1300e6]];
export const isAmateur = (hz) => AMATEUR.some(([a, b]) => hz >= a && hz <= b);

const clean = (s) => String(s ?? "").replace(/[☰ ]/g, " ").replace(/\s+/g, " ").trim();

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
	m = /^(?:RAN\s*(\d{1,2})|(\d{1,2})\s*RAN)$/.exec(t);
	if (m && Number(m[1] ?? m[2]) <= 63) return { ran: Number(m[1] ?? m[2]) };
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

const shorten = (s, n) => (s.length > n ? s.slice(0, n) : s);

// Whether this radio may transmit on a row once its owner allows amateur channels to: only where RadioReference itself
// says amateur, never on the frequency alone, and never 420-430 MHz, land mobile near the Canadian border (Line A)
export function mayTransmit(r) {
	const lineA = (hz) => hz >= 420e6 && hz < 430e6, tx = r.txHz || r.hz;
	return /\bham\b|amateur/i.test(r.tag) && isAmateur(r.hz) && isAmateur(tx) && !lineA(r.hz) && !lineA(tx);
}
export const rowUsable = (r) => r.hz > 0 && rrMode(r.mode) != null;

// Add frequencies (radioreference.js loadFrequencies) to the model. sections: [{name, rows}], a zone each. opts: {hamTx
// (true: amateur channels may transmit), zoneName (the place: the system's name)}
// Returns {name, counts: {channels, zones, contacts}, notes: [{code, n}]}. Nothing is cut to fit (rrsystem.js overLimits)
export function importChannels(m, sections, opts = {}) {
	const o = { hamTx: true, zones: true, mergeZones: true, zoneName: "RadioReference", ...opts };
	const notes = new Map();
	const note = (code, n = 1) => notes.set(code, (notes.get(code) ?? 0) + n);
	m.w2systems ??= [];
	const fresh = [];
	// a DMR row's talkgroup: the contact of that number, else a new one with the row's name
	const groupFor = (id, name) => {
		let g = [...m.contacts, ...fresh].find((x) => x.type === "group" && x.id === id && !x.trunk && ["any", "dmr"].includes(x.mode ?? "any"));
		if (!g) {
			g = newContact({ name, id, type: "group" });
			fresh.push(g);
		}
		return g;
	};
	const made = [], key = (c) => `${c.name} ${c.rxHz} ${c.mode} ${c.kind || 0} ${c.contact?.id ?? ""}`;
	const have = new Set(m.channels.map(key));
	for (const s of sections) {
		for (const r of s.rows) {
			const md = r.hz > 0 ? rrMode(r.mode) : null;
			if (!md) {
				note("mode");
				continue;
			}
			const tx = r.txHz || r.hz, tone = { ...parseRrTone(r.tone), ...(r.cc != null ? { cc: r.cc } : {}) };
			const tg = r.tg ?? tone.tg;
			const name = shorten(r.name || r.desc || (r.hz / 1e6).toFixed(4), LIMITS.name).trim();
			const c = newChannel({ name, rxHz: r.hz, txHz: tx, mode: md.mode, bw: md.bw ?? 12.5, power: 0, rxOnly: !(o.hamTx && mayTransmit(r)) });
			if (md.kind === 0 && md.mode === "fm") {
				c.rxTone = tone.tone ?? "";
				c.txTone = tone.tone ?? "";
			} else if (md.kind === 0) {
				c.colorCode = tone.cc ?? 1;
				c.timeslot = r.slot ?? tone.slot ?? 1;
				if (tg != null) c.contact = groupFor(tg, name);
			} else {
				setKind(m, c, md.kind);	// carries receive only over to the tag, and makes the record receive only
				if (md.kind === 2) c.params = { ...c.params, rxNac: tone.nac ?? NAC_ANY, txNac: tone.nac ?? c.params.txNac };
				else if (md.kind === 4) c.params = { ...c.params, rate9600: !!md.rate9600, ...(tone.ran != null ? { rxRan: tone.ran, txRan: tone.ran } : {}) };
			}
			if (have.has(key(c))) {
				note("have");
				continue;
			}
			have.add(key(c));
			if (r.enc === 2) note("encrypted");
			made.push({ section: s.name, c });
		}
	}
	const live = new Set(made.map(({ c }) => c.contact));
	m.contacts.push(...fresh.filter((g) => live.has(g)));
	for (const { c } of made) m.channels.push(c);
	if (made.length) placeSystems(m, made.map((x) => x.c), o);
	syncModes(m);
	numberAll(m);
	const zones = makeZones(m, made, o, note);
	numberAll(m);
	return { name: o.zoneName, updated: false, counts: { channels: made.length, zones, contacts: fresh.length }, notes: [...notes].map(([code, n]) => ({ code, n })) };
}

// Zones for new channels ([{section, c}]): one per section (split at 80 channels), or one. With o.mergeZones a zone of
// the section's name takes them first (a system imported again adds to its zones). Returns how many were made
export function makeZones(m, made, o, note) {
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

// The settings area (kv.js) holds the trunked system's sites and control channels and a record per talkgroup channel.
// What a save would use of it (null: more than it holds, the save would fail), and the most it holds
export const AREA_MAX = KV_SIZE - KV_HDR;
export function areaUse(m) {
	try {
		return decodeArea(encode(m).bytes).entries.reduce((n, e) => n + 4 + e.value.length, 0);
	} catch (e) {
		if (e instanceof RangeError) return null;
		throw e;
	}
}

// A system's name in the radio's 16 characters: before a colon ("Ohio MARCS-IP: Multi-Agency…"), without a trailing
// "System", cut at a word ("Lake County Public Safety System": "Lake County")
export function systemName(s) {
	let n = clean(s).split(":")[0].replace(/\s+(trunking\s+|trunked\s+)?(radio\s+)?system$/i, "").trim() || "RadioReference";
	if (n.length > LIMITS.name) {
		const cut = n.slice(0, LIMITS.name + 1).lastIndexOf(" ");
		n = (cut >= 4 ? n.slice(0, cut) : n.slice(0, LIMITS.name)).trim();
	}
	return n;
}
