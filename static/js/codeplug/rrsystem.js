// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// A trunked system (sources/radioreference.js plainSystem) into the codeplug: what each type of system becomes on this
// radio, and the sites and talkgroups the user picked. Everything comes in receive only and listen only.
//
// Nothing is cut to fit: importSystem adds all it is given, and overLimits() says what of it the codeplug can't hold.
// The caller tries it, asks, and undoes (editor/rrwizard.js).

import { LIMITS } from "./records.js?v=35cfc1ecc9";
import { newChannel, newContact, numberAll, remove, RX_TOP_HZ } from "./model.js?v=8e54b41c33";
import { MODE_LIMITS, modeAreaUse, newSystem, setKind, syncModes } from "./channelmodes.js?v=f2a90a5c1f";
import { NAC_ANY } from "./mode_p25.js?v=f3cc8473fb";
import { CAP_REPEATERS, T3_CTRL, T3_LCN } from "./mode_t3.js?v=5b85769a53";
import { SYSTEMS_MAX, TRUNK } from "./kpg.js?v=90c7db6472";
import { AREA_MAX, areaUse, makeZones, systemName } from "./rr.js?v=e6d0d58736";
import { distanceKm } from "./sources/radioreference.js";

// The radio reads a DMR trunked system's first 8 channels (RADIO_T3_CHANS)
export const T3_CHANNELS = 8;

// --- What a type becomes ---

// Each family: how it comes in ("p25", "t3": a trunked system; "nxdn": trunked channels; "freqs": receive-only channels
// on the sites' frequencies; "none"), whether the radio follows its calls, and whether its talkgroups are of use
//   oneSite  the radio's system is one site
//   lcn      channel numbers matter, 1 to this many: without them (usable()) it comes in as receive-only channels
//   may      follows only as far as the system keeps to the standard
const FAMILY = {
	p25: { as: "p25", follow: true, groups: 0xFFFF, mode: "p25" },
	t3: { as: "t3", follow: true, groups: 0xFFFFFF, mode: "dmr" },
	capmax: { as: "t3", follow: true, may: true, groups: 0xFFFFFF, mode: "dmr" },
	conplus: { as: "t3", follow: true, oneSite: true, lcn: 15, groups: 0xFFFFFF, mode: "dmr" },
	capplus: { as: "t3", follow: true, oneSite: true, lcn: CAP_REPEATERS, groups: 254, mode: "dmr" },
	xpt: { as: "t3", follow: true, oneSite: true, lcn: CAP_REPEATERS, groups: 254, mode: "dmr" },
	nxdnc: { as: "nxdn", follow: true, groups: 0xFFFF, mode: "nxdn" },
	dmr: { as: "freqs", voice: "dmr", groups: 0xFFFFFF, mode: "dmr" },		// Linked Capacity Plus, networked repeaters
	nxdnd: { as: "freqs", voice: "nxdn", groups: 0xFFFF, mode: "nxdn" },		// IDAS Type D
	analog: { as: "freqs", voice: "fm", groups: 0 },					// Type II, EDACS, LTR, MPT 1327
	none: { as: "none", groups: 0 },
};

// {family, ...FAMILY's, voice, rate9600, guess}: guess says the NXDN rate isn't in RadioReference's words (4800 then, the
// commoner). Where a system carries both FM and P25 voice, most of its talkgroups decide
export function profile({ type = "", flavor = "", voice = "", groups = [] }) {
	const all = `${type} ${flavor}`, v = String(voice);
	const is = (re) => re.test(all);
	const out = (family, more = {}) => ({ family, ...FAMILY[family], ...more });
	if (is(/tetra|open\s*sky|iden\b|x2[- ]?tdma/i) || /provoice|tetra|opensky|x2[- ]?tdma/i.test(v) && !/analog/i.test(v)) return out("none");
	if (is(/project\s*25|\bp-?25\b|apco[- ]?25/i)) return out("p25", { phase2: is(/phase\s*(ii|2)\b/i) });
	if (is(/connect\s*plus/i)) return out("conplus");
	if (is(/capacity\s*max/i)) return out("capmax");
	if (is(/capacity\s*plus/i)) return is(/linked|multi/i) ? out("dmr") : out("capplus");
	if (is(/tier\s*(3|iii)\b/i)) return out("t3");
	if (is(/\bxpt\b/i)) return out("xpt");
	if (is(/\bdmr\b|trbo|mototrbo/i)) return out("dmr");
	if (is(/nxdn|nexedge|idas/i)) {
		const rate = /9600/.test(`${all} ${v}`) ? { rate9600: true } : /4800/.test(`${all} ${v}`) ? { rate9600: false } : { rate9600: false, guess: "rate" };
		return out(is(/type[- ]?d\b/i) ? "nxdnd" : "nxdnc", rate);
	}
	// a kind this radio follows nothing of: its frequencies, by the voice on them
	const p25 = /apco|p-?25|project\s*25|\bcai\b/i.test(v), fm = /analog/i.test(v);
	const digital = p25 && (!fm || groups.filter((g) => !g.analog).length > groups.length / 2);
	return out("analog", digital ? { voice: "p25" } : {});
}

// --- What of a system is usable ---

const inReach = (f) => f.hz >= 16000000 && f.hz <= RX_TOP_HZ;
// A site's control channels: those marked, or every frequency when none is ({freqs, marked})
export function controls(site) {
	const ok = site.freqs.filter(inReach), ctl = ok.filter((f) => f.control);
	return ctl.length ? { freqs: ctl, marked: true } : { freqs: ok, marked: false };
}

// The repeaters of a Capacity Plus, Connect Plus or XPT site: [{hz, control, cc, lcn (null: not known)}]. RadioReference
// numbers Capacity Plus and XPT either by repeater (1-8) or by timeslot (1-16, two to a repeater)
const freeChannel = (prof) => prof.family === "capplus" || prof.family === "xpt";	// no control channel: any repeater may be it
export function repeaters(site, prof) {
	const by = new Map();
	for (const f of site.freqs.filter(inReach)) if (!by.has(f.hz)) by.set(f.hz, f);
	const rows = [...by.values()], known = rows.map((f) => f.lcn).filter((n) => n != null);
	const slots = freeChannel(prof) && known.some((n) => n > prof.lcn) && known.every((n) => n <= 2 * prof.lcn);
	const out = rows.map((f) => {
		const n = f.lcn == null ? null : slots ? Math.ceil(f.lcn / 2) : f.lcn;
		return { hz: f.hz, control: f.control, cc: f.cc, lcn: n != null && n <= prof.lcn ? n : null };
	});
	const seen = new Set();	// a number twice is no number
	for (const r of out) {
		if (r.lcn != null && seen.has(r.lcn)) r.lcn = null;
		seen.add(r.lcn);
	}
	return out;
}
export const lcnsOk = (rows, prof) => rows.every((r) => Number.isInteger(r.lcn) && r.lcn >= 1 && r.lcn <= prof.lcn) && new Set(rows.map((r) => r.lcn)).size === rows.length;

// The profile these sites can really have: a Motorola site whose repeater numbers (or whose control channels, more of
// them than the radio hunts on) aren't known can't be followed, so its frequencies come in as channels.
// why: "no_lcn" or "no_control"
export function usableProfile(prof, sites) {
	if (!prof.oneSite || !sites.length) return prof;
	const rows = repeaters(sites[0], prof);
	const why = !lcnsOk(rows, prof) ? "no_lcn" : prof.family === "conplus" && !rows.some((r) => r.control) && rows.length > T3_CTRL ? "no_control" : null;
	return why ? { family: "dmr", ...FAMILY.dmr, oneSite: true, why } : prof;
}

export const siteUsable = (site) => site.freqs.some(inReach);
export const groupUsable = (g, prof) => prof.groups > 0 && g.id <= prof.groups;
// Encrypted calls and talkgroups no longer used aren't worth a channel until asked for
export const groupDefault = (g) => !g.old && g.enc !== 2;

// NXDN sites that send channel numbers follow a line, base + number x spacing: the line through the numbers
// RadioReference lists, or null
export function nxdnPlan(site) {
	const p = site.freqs.filter((f) => f.chan >= 1 && f.chan <= 1023).sort((a, b) => a.chan - b.chan);
	const a = p[0], b = p.at(-1);
	if (!a || a.chan === b.chan) return null;
	const spacing = (b.hz - a.hz) / (b.chan - a.chan), base = a.hz - a.chan * spacing;
	if (!(spacing >= 125 && spacing <= 100000) || spacing % 125 || base < 1000000 || p.some((f) => f.hz !== base + f.chan * spacing)) return null;
	return { planBaseHz: base, planSpacingHz: spacing };
}

// --- What of it is here already ---

const cut = (s, n) => String(s ?? "").trim().slice(0, n).trim();

// The system as an earlier import (or the owner) made it: {w2, trunk, groups (numbers with a contact), sites (rfss.site)}
export function already(m, sys, prof) {
	const none = { w2: -1, trunk: null, groups: new Set(), sites: new Set() };
	const type = { p25: TRUNK.p25t.type, t3: TRUNK.dmrt.type }[prof.as];
	if (!type) return none;
	const hz = new Set(sys.sites.flatMap((s) => controls(s).freqs.map((f) => f.hz)));
	const same = (x) => {
		if (x.type !== type) return false;
		if (prof.as === "p25" && sys.wacn != null && sys.sysid != null && x.fields.wacn != null && x.fields.sysid != null) return x.fields.wacn === sys.wacn && x.fields.sysid === sys.sysid;
		return x.entries.some((e) => e.cls === 0 && e.control && hz.has(e.rxHz));
	};
	const trunk = (m.systems ?? []).find(same);
	if (!trunk) return none;
	return {
		w2: (m.w2systems ?? []).findIndex((s) => s.trunk === trunk), trunk,
		groups: new Set(m.contacts.filter((c) => c.type === "group" && c.trunk === trunk).map((c) => c.id)),
		sites: new Set(trunk.entries.filter((e) => e.cls === 0 && e.control).map((e) => e.rxHz)),
	};
}

// --- Import ---

// pick: {sites (of sys.sites), groups (of sys.groups), drop (true: the talkgroups of an earlier import that aren't
// picked go)}. prof: usableProfile's
// Returns {name, updated, counts: {systems, sites, controls, channels, zones, contacts, dropped}, notes: [{code, n}]}
export function importSystem(m, sys, prof, pick) {
	const notes = new Map();
	const note = (code, n = 1) => n && notes.set(code, (notes.get(code) ?? 0) + n);
	m.w2systems ??= [];
	m.systems ??= [];
	const sites = pick.sites.filter(siteUsable), groups = pick.groups.filter((g) => groupUsable(g, prof));
	const have = already(m, sys, prof);
	const counts = { systems: 0, sites: sites.length, controls: 0, channels: 0, zones: 0, contacts: 0, dropped: 0 };
	if (prof.why) note(prof.why);
	if (prof.guess) note(prof.guess);
	const base = systemName(sys.name);
	const free = (list) => {	// a name no other system has
		let n = base;
		for (let i = 2; list.some((x) => x.name === n); i++) n = `${cut(base, MODE_LIMITS.name - 1 - String(i).length)} ${i}`;
		return n;
	};

	// The KPG system (kpg.js) the channels belong to, and the trunked system behind it
	let w2 = have.w2, trunk = have.trunk;
	const madeW2 = (proto) => {
		m.w2systems.push({ name: trunk ? trunk.name : free(m.w2systems), proto, squelch: null, tot: null, bw: null, rxList: null, ...(trunk ? { trunk } : {}) });
		return m.w2systems.length - 1;
	};
	const proto = { p25: "p25t", t3: "dmrt" }[prof.as];
	if (proto) {
		if (!trunk) {
			trunk = newSystem(m, TRUNK[proto].type, free([...m.systems, ...m.w2systems]));
			trunk.tx = false;	// listen only, whatever the type's default
			m.systems.push(trunk);
			numberAll(m);
			counts.systems = 1;
		}
		if (w2 < 0) w2 = madeW2(proto);
		trunk.fields = { ...trunk.fields };	// undo (editor/undo.js) keeps the old ones by reference
		(prof.as === "p25" ? p25System : dmrSystem)(trunk, sys, prof, sites, pick, note, counts);
	}
	const name = trunk?.name ?? base;

	// Contacts: one of the same system and number stays as its owner named it
	const contact = (id, label) => {
		let c = m.contacts.find((x) => x.type === "group" && x.id === id && (x.trunk ?? null) === trunk && [prof.mode, "any"].includes(x.mode ?? "any"));
		if (!c) {
			c = newContact({ name: cut(label, LIMITS.name) || `TG ${id}`, id, type: "group", ...(prof.mode ? { mode: prof.mode } : {}), ...(trunk ? { trunk } : {}) });
			m.contacts.push(c);
			counts.contacts++;
		}
		return c;
	};
	const cats = new Map(sys.categories.map((c) => [c.id, c.name]));
	const made = [];	// [{section, c}]
	const mine = new Map(m.channels.filter((c) => trunk && c.system === trunk && c.contact).map((c) => [c.contact, c]));
	const wanted = new Set();
	for (const g of groups) {
		const to = contact(g.id, g.name || g.desc);
		wanted.add(to);
		if (g.enc === 2) note("encrypted");
		if (g.enc === 1) note("partial");
		if (g.tdma) note("tdma");
		if (!proto || mine.has(to)) continue;
		const c = newChannel({ name: to.name, w2sys: w2 });
		setKind(m, c, TRUNK[proto].kind);
		Object.assign(c, { tagTx: false, system: trunk, contact: to });
		mine.set(to, c);
		m.channels.push(c);
		made.push({ section: cats.get(g.cat) || name, c });
	}
	if (pick.drop && have.trunk) {
		const old = new Set(m.contacts.filter((c) => c.type === "group" && c.trunk === trunk && !wanted.has(c)));
		remove(m, "channels", m.channels.filter((c) => c.system === trunk && old.has(c.contact)));
		remove(m, "contacts", [...old]);
		counts.dropped = old.size;
	}

	// Channels of their own frequency: NXDN trunking's control channels, or everything a site has
	if (prof.as === "nxdn" || prof.as === "freqs") {
		const voice = prof.as === "nxdn" ? "nxdn" : prof.voice;
		const kind = { nxdn: 4, p25: 2 }[voice] ?? 0;
		w2 = m.w2systems.findIndex((s) => s.proto === voice && (s.name === base || s.name.startsWith(cut(base, 14))));
		for (const s of sites) {
			const { freqs, marked } = prof.as === "nxdn" ? controls(s) : { freqs: s.freqs.filter(inReach), marked: true };
			if (!marked) note("unmarked");
			const plan = prof.as === "nxdn" ? nxdnPlan(s) : null;
			for (const f of new Map(freqs.map((x) => [x.hz, x])).values()) {
				const same = m.channels.find((c) => c.rxHz === f.hz && c.kind === kind && (kind || c.mode === voice) && (prof.as !== "nxdn" || c.params?.trunk));
				if (same || made.some(({ c }) => c.rxHz === f.hz)) {
					note("have");
					continue;
				}
				if (w2 < 0) {
					w2 = madeW2(voice);
					counts.systems = 1;
				}
				const c = newChannel({ name: freqName(s, f, freqs.length > 1 || sites.length > 1), rxHz: f.hz, txHz: f.hz, mode: voice === "fm" ? "fm" : "dmr", rxOnly: true, w2sys: w2 });
				if (voice === "dmr") c.colorCode = f.cc ?? 1;
				if (kind) {
					setKind(m, c, kind);
					c.tagTx = false;
				}
				if (kind === 2) c.params = { ...c.params, rxNac: s.nac ?? NAC_ANY };
				if (kind === 4) {
					c.params = { ...c.params, rate9600: !!prof.rate9600, rxRan: s.ran ?? 0, txRan: s.ran ?? 1,
						...(prof.as === "nxdn" ? { trunk: true, trunkAll: true, planBaseHz: 0, planSpacingHz: 0, ...plan } : {}) };
				}
				if (prof.as === "nxdn" && f.control) counts.controls++;
				m.channels.push(c);
				made.push({ section: name, c });
			}
		}
	}

	syncModes(m);
	numberAll(m);
	counts.channels = made.length;
	counts.zones = made.length ? makeZones(m, made, { zones: true, zoneName: name, mergeZones: true }, note) : 0;
	return { name, updated: !!have.trunk, counts, notes: [...notes].map(([code, n]) => ({ code, n })) };
}

function freqName(site, f, many) {
	const mhz = (f.hz / 1e6).toFixed(4);
	if (!many) return cut(site.name || mhz, LIMITS.name);
	return `${cut(site.name, LIMITS.name - 1 - mhz.length)} ${mhz}`.trim();
}

function p25System(x, sys, prof, sites, pick, note, counts) {
	const nacs = new Set(sites.map((s) => s.nac));
	Object.assign(x.fields, { wacn: sys.wacn ?? x.fields.wacn, sysid: sys.sysid != null ? sys.sysid & 0xFFF : x.fields.sysid, ccNac: nacs.size === 1 ? [...nacs][0] : null });
	const byte = (v) => (v != null && v >= 0 && v <= 254 ? v : null);
	const kept = x.entries.filter((e) => e.cls !== 1 && !(e.cls === 0 && e.control));	// a channel plan entered by hand
	x.entries = [...sites.flatMap((s, group) => {
		const { freqs, marked } = controls(s);
		if (!marked) note("unmarked");
		counts.controls += freqs.length;
		return [{ cls: 1, group, control: false, flags: 0, rxHz: 0, txHz: 0, rfss: byte(s.rfss), site: byte(s.number), raw: null },
			...freqs.map((f) => ({ cls: 0, group, control: true, flags: 0, iden: 0, chanNo: 0, rxHz: f.hz, txHz: 0, raw: null }))];
	}), ...kept];
}

const MODELS = ["tiny", "small", "large", "huge"];
function dmrSystem(x, sys, prof, sites, pick, note, counts) {
	const row = (f, chan, control) => ({ cls: 0, group: 0xFF, flags: 0, control, chan, rxHz: f.hz, txHz: 0, cc: f.cc, raw: null });
	let rows;
	if (prof.oneSite) {
		const list = (sites[0] ? repeaters(sites[0], prof) : []).sort((a, b) => (a.lcn ?? 99) - (b.lcn ?? 99));
		const anyControl = list.some((f) => f.control);
		if (prof.family === "conplus" && list.length && !anyControl) note("unmarked");
		rows = list.map((f) => row(f, f.lcn ?? 0, freeChannel(prof) || !anyControl || f.control));
	} else {
		rows = [];
		const used = new Set(sites.flatMap((s) => s.freqs.map((f) => f.lcn)));
		let spare = T3_LCN;
		const add = (f, control) => {
			if (rows.some((r) => r.rxHz === f.hz)) return;
			let chan = f.lcn != null && f.lcn <= T3_LCN ? f.lcn : null;
			if (chan == null) {
				// a control channel is found by its frequency; a voice channel is no use without its number
				if (!control) return;
				while (used.has(spare)) spare--;
				chan = spare--;
			}
			rows.push(row(f, chan, control));
		};
		for (const s of sites) {
			const { freqs, marked } = controls(s);
			if (!marked) note("unmarked");
			for (const f of freqs) add(f, true);
		}
		for (const s of sites) for (const f of s.freqs.filter(inReach)) add(f, false);
		const model = MODELS.findIndex((w) => new RegExp(`\\b${w}\\b`, "i").test(sys.model));
		if (model >= 0) x.fields.model = model;
		x.fields.learnSystem = true;	// listening: whichever system answers on these control channels
	}
	// control channels first: the radio takes them in order, and reads no more than its first 8 channels
	rows = [...rows.filter((r) => r.control), ...rows.filter((r) => !r.control)];
	const ctl = rows.filter((r) => r.control).length, room = Math.max(T3_CHANNELS, ctl);
	note("voice_channels", rows.length - Math.min(rows.length, room));
	x.entries = rows.slice(0, room);
	counts.controls = ctl;
	const ccs = new Set(rows.map((r) => r.cc).filter((v) => v != null));
	if (ccs.size) x.fields.colorCode = [...ccs][0];
	x.fields.connectPlus = prof.family === "conplus";
	x.fields.capacityPlus = prof.family === "capplus";
	x.fields.xpt = prof.family === "xpt";
}

// --- What to start with ---

const NEAR_KM = 80;
const SITES_START = { p25: 8, nxdn: 4, freqs: 3 };

// The sites ticked to begin with: those of an earlier import, else the nearest to at (a ZIP code's place), else the
// county's, else the first; as many as the radio hunts through well. where: {at, county}
export function startSites(sys, prof, have, { at = null, county = "" } = {}) {
	const ok = sys.sites.filter(siteUsable);
	const old = ok.filter((s) => controls(s).freqs.some((f) => have.sites.has(f.hz)));
	if (old.length) return prof.oneSite ? old.slice(0, 1) : old;
	const list = sortSites(ok, at), plain = (s) => String(s).toLowerCase().replace(/\s+(county|parish|borough)$/, "").trim();
	const placed = at && list.some((s) => s.at);
	let near = placed ? list.filter((s, i) => i === 0 || (distanceKm(at, s.at) ?? Infinity) <= NEAR_KM) : [];
	if (!near.length && county) near = list.filter((s) => plain(s.county) === plain(county));
	if (!near.length) near = list;
	if (prof.oneSite) return near.slice(0, 1);
	if (prof.as !== "t3") return near.slice(0, SITES_START[prof.as] ?? 0);
	const out = [];	// a DMR system has room for so many control channels
	let n = 0;
	for (const s of near) {
		n += controls(s).freqs.length;
		if (n > T3_CTRL && out.length) break;
		out.push(s);
	}
	return out;
}

// Nearest first; those with no place after them, in the order given
export function sortSites(sites, at) {
	if (!at) return sites.slice();
	return sites.map((s) => [distanceKm(at, s.at) ?? Infinity, s]).sort((a, b) => (a[0] === b[0] ? 0 : a[0] - b[0])).map(([, s]) => s);
}

// The talkgroups ticked to begin with: an earlier import's, else those worth a channel (groupDefault), whole categories
// in RadioReference's order for as long as fits(groups) holds. {groups, all: whether every one of them fits}
export function startGroups(sys, prof, have, fits) {
	const ok = sys.groups.filter((g) => groupUsable(g, prof));
	if (have.groups.size) return { groups: ok.filter((g) => have.groups.has(g.id)), all: true };
	const good = ok.filter(groupDefault);
	const cats = [...new Set([...sys.categories.map((c) => c.id), ...good.map((g) => g.cat)])].filter((c) => good.some((g) => g.cat === c));
	const first = (n) => {
		const on = new Set(cats.slice(0, n));
		return good.filter((g) => on.has(g.cat));
	};
	let lo = 0, hi = cats.length;
	if (hi && fits(first(hi))) lo = hi;
	else {
		hi--;
		while (lo < hi) {
			const mid = (lo + hi + 1) >> 1;
			if (fits(first(mid))) lo = mid;
			else hi = mid - 1;
		}
	}
	return { groups: first(Math.max(0, lo)), all: lo === cats.length };
}

// --- Whether it fits ---

// How full each part is ({used, max}): the settings area holds sites, control channels and what a trunked channel adds
export function room(m) {
	let area = areaUse(m);
	if (area == null) {
		try {
			area = Math.max(AREA_MAX + 1, modeAreaUse(m, m.base.bytes, () => new Map()).used);
		} catch {
			area = AREA_MAX + 1;
		}
	}
	return {
		area: { used: area, max: AREA_MAX },
		channels: { used: m.channels.length, max: LIMITS.channels },
		contacts: { used: m.contacts.length, max: LIMITS.contacts },
		zones: { used: m.zones.length, max: LIMITS.zones },
	};
}

// What the codeplug can't hold after importSystem (r: what it returned): codes, in the order worth fixing them
export function overLimits(m, prof, r) {
	const use = room(m), out = Object.keys(use).filter((k) => use[k].used > use[k].max);
	const note = (code) => r.notes.some((x) => x.code === code);
	if (note("too_many_zones") && !out.includes("zones")) out.push("zones");
	if ((m.systems ?? []).length > MODE_LIMITS.systems || m.w2systems.length > SYSTEMS_MAX) out.push("systems");
	if ((m.systems ?? []).reduce((n, s) => n + s.entries.length, 0) > MODE_LIMITS.entries) out.push("entries");
	if (prof.as === "p25" && r.counts.sites > 255) out.push("sites");
	if (prof.as === "t3" && r.counts.controls > (freeChannel(prof) ? CAP_REPEATERS : T3_CTRL)) out.push("controls");
	return { use, over: out };
}
