// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// MDC-1200 unit names (N2UGS firmware, core/radio/radio.h "MDC-1200 unit names"). The radio names a unit it decodes
// from a private contact with the ID  block << 16 | unit, in the zone's block, then the shared block. The blocks come
// from the zone list table in the settings area (key 0x7E00): 5-byte entries, the FNV-1a hash of a zone's name (u32 LE,
// trailing spaces dropped; hash 0 is the shared list) and its block (1-255). Without a table the shared block is 0xFF.
// The same IDs can also be in the radio's ID database; those this editor doesn't show and never removes.
//
// In the model: m.mdcUnits = [{ number, zone, unit, name }], zone a reference into m.zones (null: the shared list,
// every zone), unit 0-0xFFFF; number is the contact slot the unit is saved in. Their contacts are taken out of
// m.contacts when a codeplug opens and put back, with their IDs, when it's saved. m.mdcTable keeps the table's entries
// as read ([{ hash, block, zone }]), so a zone's block, and any entry this editor has no use for, stay as they were.

import { decodeArea, getValue, setValue, dedupe, putArea } from "./kv.js?v=1d6c7e0b1c";

export const MDC_ZONES_KEY = 0x7E00;
export const MDC_TABLE_MAX = 68;	// RADIO_MDC_ZONES_MAX
const ENTRY = 5;
const SHARED_DEFAULT = 0xFF;	// RADIO_MDC_SHARED_DEF: the shared block without a table
const FIRST_BLOCK = 0xA0;	// new blocks: above every 7-digit DMR ID (9999999 is 0x98967F)

// The radio's hash of a zone name (radio_mdc_zone_hash): FNV-1a over its Latin-1 bytes, trailing spaces dropped
export function zoneHash(name) {
	const s = String(name ?? "").replace(/ +$/, "");
	let h = 2166136261;
	for (let i = 0; i < s.length; i++) {
		const c = s.charCodeAt(i);
		h = Math.imul(h ^ (c < 0x100 && c !== 0xFF ? c : 0x3F), 16777619) >>> 0;
	}
	return h >>> 0;
}

export const unitHex = (u) => (Number.isInteger(u) ? u.toString(16).toUpperCase().padStart(4, "0") : "");

function readTable(bytes) {
	const t = getValue(decodeArea(bytes).entries, MDC_ZONES_KEY);
	if (!t) return null;
	const out = [];
	for (let i = 0; i + ENTRY <= t.length; i += ENTRY) {
		out.push({ hash: (t[i] | (t[i + 1] << 8) | (t[i + 2] << 16) | (t[i + 3] << 24)) >>> 0, block: t[i + 4] });
	}
	return out;
}

// After the contacts and zones are decoded
export function decodeMdc(m, bytes) {
	const table = readTable(bytes);
	const zonesByHash = new Map(m.zones.map((z) => [zoneHash(z.name), z]));
	m.mdcTable = (table ?? []).map((e) => ({ ...e, zone: e.hash ? zonesByHash.get(e.hash) ?? null : null }));
	const blocks = new Map();	// block -> zone (null: shared)
	if (table) {
		for (const e of m.mdcTable) if (e.block && !blocks.has(e.block)) blocks.set(e.block, e.hash ? e : null);
	} else {
		blocks.set(SHARED_DEFAULT, null);
	}
	m.mdcUnits = [];
	const gone = new Map();	// one stand-in per table entry whose zone is gone
	const zoneOf = (e) => e.zone ?? (gone.get(e.hash) ?? gone.set(e.hash, { name: null, hash: e.hash, gone: true }).get(e.hash));
	m.contacts = m.contacts.filter((c) => {
		const b = c.id >>> 16;
		if (c.type !== "private" || !blocks.has(b)) return true;
		const e = blocks.get(b);
		// a block whose zone is gone keeps its units, with the zone shown by the table entry they belong to
		m.mdcUnits.push({ number: c.number, zone: e ? zoneOf(e) : null, unit: c.id & 0xFFFF, name: c.name });
		return false;
	});
}

// The blocks and table a save writes: the shared list's block, each zone's, and the table's entries
export function mdcPlan(m) {
	const units = m.mdcUnits ?? [];
	const entries = (m.mdcTable ?? []).map((e) => ({ ...e }));
	const hadTable = (m.mdcTable ?? []).length > 0;
	const used = new Set(entries.map((e) => e.block));
	for (const c of m.contacts) used.add(c.id >>> 16);
	const free = () => {
		for (let b = FIRST_BLOCK; b <= 0xFE; b++) if (!used.has(b)) { used.add(b); return b; }
		for (let b = 0x99; b < FIRST_BLOCK; b++) if (!used.has(b)) { used.add(b); return b; }
		return 0;
	};
	// the shared list: the table's entry, the default block without a table, or a new entry when one is needed
	let shared = entries.find((e) => e.hash === 0);
	if (!shared && !hadTable) shared = { hash: 0, block: SHARED_DEFAULT, zone: null, implicit: true };
	const blockOf = new Map();	// zone object -> entry
	for (const e of entries) if (e.zone) blockOf.set(e.zone, e);
	for (const u of units) {
		if (u.zone == null) {
			if (!shared) entries.unshift((shared = { hash: 0, block: free(), zone: null }));
		} else if (!blockOf.has(u.zone)) {
			const e = u.zone.gone ? entries.find((x) => x.hash === u.zone.hash) : null;
			const entry = e ?? { hash: zoneHash(u.zone.name), block: free(), zone: u.zone };
			if (!e) entries.push(entry);
			blockOf.set(u.zone, entry);
		}
	}
	// a zone renamed since: its entry follows the new name
	for (const e of entries) if (e.zone && !e.zone.gone && m.zones.includes(e.zone)) e.hash = zoneHash(e.zone.name);
	const contacts = units.map((u) => {
		const e = u.zone == null ? shared : blockOf.get(u.zone);
		return { number: u.number ?? null, name: u.name, id: ((e?.block ?? 0) << 16 | (u.unit & 0xFFFF)) >>> 0, type: "private", timeslot: 0, mdc: u };
	});
	const write = (shared && !shared.implicit) || entries.some((e) => e.hash !== 0) || hadTable;
	return { contacts, table: write ? entries.filter((e) => !e.implicit) : null };
}

// Saving: the units' contacts join m.contacts for encode(), which numbers and writes them; then they leave again, each
// unit keeping its slot. Returns what encode returned
export function withMdcContacts(m, encode) {
	if (!m.mdcUnits?.length && !m.mdcTable?.length) return encode();
	const plan = mdcPlan(m);
	const saved = m.contacts;
	m.contacts = [...saved, ...plan.contacts];
	try {
		const out = encode(plan);
		for (const c of plan.contacts) c.mdc.number = c.number;
		return out;
	} finally {
		m.contacts = saved;
	}
}

// The zone table, when the plan has one (after the rest of the settings area is written)
export function encodeMdcTable(bytes, plan) {
	if (!plan?.table) return;
	const area = decodeArea(bytes);
	if (area.state === "newer") return;
	const t = new Uint8Array(plan.table.length * ENTRY);
	plan.table.forEach((e, i) => {
		const o = i * ENTRY;
		t[o] = e.hash & 0xFF; t[o + 1] = (e.hash >>> 8) & 0xFF; t[o + 2] = (e.hash >>> 16) & 0xFF; t[o + 3] = e.hash >>> 24;
		t[o + 4] = e.block;
	});
	const have = getValue(area.entries, MDC_ZONES_KEY);
	if (have && have.length === t.length && have.every((x, i) => x === t[i])) return;
	putArea(bytes, setValue(dedupe(area.entries), MDC_ZONES_KEY, t));
}

export function validateMdc(m, err, warn) {
	const units = m.mdcUnits ?? [];
	const seen = new Map();
	for (const u of units) {
		if (!u.name) err("mdcUnits", u, "name", "no_name");
		else if (u.name.length > 16) err("mdcUnits", u, "name", "too_long", { max: 16 });
		if (!(Number.isInteger(u.unit) && u.unit >= 0 && u.unit <= 0xFFFF)) err("mdcUnits", u, "unit", "mdc_unit");
		if (u.zone?.gone) warn("mdcUnits", u, "zone", "mdc_zone_gone");
		const key = `${u.zone == null ? "" : u.zone.gone ? `#${u.zone.hash}` : m.zones.indexOf(u.zone)}|${u.unit}`;
		if (seen.has(key)) err("mdcUnits", u, "unit", "mdc_dup", { unit: unitHex(u.unit) });
		seen.set(key, u);
	}
	try {
		const plan = mdcPlan(m);
		if ((plan.table?.length ?? 0) > MDC_TABLE_MAX) err("mdcUnits", null, null, "mdc_table_full", { max: MDC_TABLE_MAX });
		if (plan.contacts.some((c) => !(c.id >>> 16))) err("mdcUnits", null, null, "mdc_no_block");
	} catch (e) {
		err("mdcUnits", null, null, "mdc_no_block");
	}
}
