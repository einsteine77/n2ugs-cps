// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// RepeaterBook listings (api/export.php; in the web editor api/programming.php, webRow()) as channels, and a zone for them. Only the listings picked are kept, and only
// what a channel holds. Frequencies are listed from the repeater's side: its output is received, its input transmitted
// on, PL is the tone it needs, TSQ the one it sends. A tone or code that can't be read is left out and said, never
// guessed. Channels and zones alone: no system or personality is made.

import { parseTone } from "./fields.js?v=bf17be22b4";
import { LIMITS } from "./records.js?v=35cfc1ecc9";
import { newChannel, numberAll } from "./model.js?v=8e54b41c33";
import { setKind, syncModes } from "./channelmodes.js?v=f2a90a5c1f";
import { NAC_ANY } from "./mode_p25.js?v=f3cc8473fb";
import { isAmateur, makeZones } from "./rr.js?v=e6d0d58736";

export const SITE = "https://www.repeaterbook.com/";
export const TOKENS = `${SITE}user/api_apps.php`;
// The listing's own page; the site's when its numbers are missing
const ownPage = (u) => typeof u === "string" && /^https:\/\/(www\.)?repeaterbook\.com\/[\x21-\x7E]*$/.test(u);
export const listingUrl = (r) => (ownPage(r.url) ? r.url : /^\d{1,2}$/.test(r["State ID"] ?? "") && /^\d+$/.test(r["Rptr ID"] ?? "")
	? `${SITE}repeaters/details.php?state_id=${r["State ID"].padStart(2, "0")}&ID=${r["Rptr ID"]}` : SITE);

// A listing of the web lookup, as one of the export's: FM on 2 m and 70 cm, open and on the air. What the radio receives
// is the repeater's output, and the tone it sends the repeater's PL. A blank tone was not supplied, which doesn't mean
// there is none: "unset" says so. null: no frequency on those bands
export function webRow(x, state) {
	const f = Number(x.receive_mhz);
	if (!((f >= 144 && f <= 148) || (f >= 420 && f <= 450))) return null;
	const blank = (s) => !String(s ?? "").trim();
	return { unset: blank(x.tx_tone) || blank(x.rx_tone), "State ID": state, Frequency: String(x.receive_mhz), "Input Freq": String(x.transmit_mhz ?? ""), PL: String(x.tx_tone ?? ""), TSQ: String(x.rx_tone ?? ""),
		"Nearest City": String(x.city ?? ""), Callsign: String(x.callsign ?? ""), "FM Analog": "Yes", url: x.url };
}

// The modes a listing can be a channel in: [the listing's field, name, channel kind]
const MODES = [["FM Analog", "FM", 0], ["DMR", "DMR", 0], ["APCO P-25", "P25", 2], ["NXDN", "NXDN", 4], ["System Fusion", "YSF", 6], ["M17", "M17", 7], ["D-Star", "D-STAR", 9]];
export const modesOf = (r) => MODES.filter(([f]) => /^(yes|y|1|true)$/i.test((r[f] ?? "").trim())).map(([, name]) => name);

const hz = (s) => (/^\d+(\.\d+)?$/.test(String(s ?? "").trim()) ? Math.round(Number(s) * 1e6) : 0);
export const rxOf = (r) => hz(r.Frequency);
export const txOf = (r) => hz(r["Input Freq"]);
// {tone} as a channel stores it ("" none), and bad when there is one we can't read
export function toneOf(s) {
	const x = String(s ?? "").trim();
	if (!x || /^(csq|none|0|0\.0)$/i.test(x)) return { tone: "" };
	const v = parseTone(x);
	return v == null ? { tone: "", bad: true } : { tone: v };
}
const within = (s, max, base = 10) => {
	const x = String(s ?? "").trim(), n = (base === 16 ? /^[0-9a-f]+$/i : /^\d+$/).test(x) ? parseInt(x, base) : -1;
	return n >= 0 && n <= max ? n : null;
};
export const onAir = (r) => !/off/i.test(r["Operational Status"] ?? "");

// Transmit only where both frequencies are amateur, and not in 420-430 MHz: land mobile near the Canadian border
const mayTx = (rx, tx) => tx > 0 && [rx, tx].every((f) => isAmateur(f) && !(f >= 420e6 && f < 430e6));

// The channel of one listing in one mode, without a name: {c, notes}
function channelOf(m, r, mode, tx) {
	const rxHz = rxOf(r), txHz = txOf(r) || rxHz, notes = [];
	const c = newChannel({ rxHz, txHz, mode: mode === "FM" ? "fm" : "dmr", power: 0, bw: /12\.5/.test(r["FM Bandwidth"] ?? "") ? 12.5 : mode === "FM" ? 25 : 12.5, rxOnly: !(tx && mayTx(rxHz, txOf(r))) });
	if (tx && c.rxOnly) notes.push("listen");
	const kind = MODES.find(([, n]) => n === mode)[2];
	if (kind) setKind(m, c, kind);
	if (mode === "FM") {
		const up = toneOf(r.PL), down = toneOf(r.TSQ);
		Object.assign(c, { txTone: up.tone, rxTone: down.tone });
		if (up.bad || down.bad) notes.push("tone");
		if (r.unset) notes.push("unset");
	} else if (mode === "DMR") {
		const cc = within(r["DMR Color Code"], 15);
		c.colorCode = cc ?? 1;
		notes.push(cc == null ? "cc" : "dmr");
	} else if (mode === "P25") {
		const nac = within(r["P-25 NAC"], 0xFFF, 16);
		c.params = { ...c.params, rxNac: nac ?? NAC_ANY, ...(nac != null ? { txNac: nac } : {}) };
		if (nac == null) notes.push("nac");
	} else if (mode === "NXDN") {
		c.params = { ...c.params, rate9600: false };	// amateur NXDN is 6.25 kHz; no RAN is listed
		notes.push("ran");
	} else if (mode === "YSF") {
		const up = within(r["YSF DG ID Uplink"], 127), down = within(r["YSF DG IS Downlink"] ?? r["YSF DG ID Downlink"], 127);
		c.params = { ...c.params, ...(up != null ? { txDgid: up } : {}), ...(down != null ? { rxDgid: down } : {}) };
	} else if (mode === "M17") {
		const can = within(r["M17 CAN"], 15);
		if (can == null) notes.push("can");
		else c.params = { ...c.params, can };
	} else if (mode === "D-STAR") notes.push("dstar");
	return { c, notes };
}

const same = (a, b) => a.rxHz === b.rxHz && a.txHz === b.txHz && a.mode === b.mode && (a.kind || 0) === (b.kind || 0) &&
	(a.kind || (a.mode === "fm" ? a.txTone === b.txTone : a.colorCode === b.colorCode));
// The codeplug's channel for a listing in a mode, if it has one
export function existing(m, r, mode) {
	const { c } = channelOf(m, r, mode, false);
	return m.channels.find((x) => same(x, c)) ?? null;
}

// "W2XYZ Buffalo" in 16 characters; with the frequency, then the mode, when that is taken
function nameFor(r, mode, taken) {
	const call = (r.Callsign ?? "").trim().toUpperCase().slice(0, 8) || "RPTR", mhz = (rxOf(r) / 1e6).toFixed(3);
	const city = (r["Nearest City"] ?? "").normalize("NFD").replace(/[^\x20-\x7E]/g, "").trim();
	const list = [`${call} ${city}`, `${call} ${mhz}`, `${mhz} ${mode}`, `${call} ${mode}`].map((s) => s.slice(0, LIMITS.name).trim());
	for (let i = 2; i < 100; i++) list.push(`${`${call} ${mode}`.slice(0, LIMITS.name - 3).trim()} ${i}`);
	const name = list.find((s) => !taken.has(s)) ?? list[0];
	taken.add(name);
	return name;
}

// picks: [{row, mode}]; opts: {zone (a zone's name; "" none), tx (transmit where it is allowed)}. A channel the codeplug
// has is not made again, only put in the zone. Returns {counts: {channels, zones, contacts}, have, notes: [{code, n}]}
export function importRepeaters(m, picks, { zone = "", tx = true } = {}) {
	const notes = new Map(), note = (code, n = 1) => notes.set(code, (notes.get(code) ?? 0) + n);
	const taken = new Set(m.channels.map((c) => c.name)), list = [];
	let made = 0, have = 0;
	for (const { row, mode } of picks) {
		const old = existing(m, row, mode);
		if (old) {
			have++;
			if (!list.includes(old)) list.push(old);
			continue;
		}
		const x = channelOf(m, row, mode, tx);
		x.c.name = nameFor(row, mode, taken);
		x.notes.forEach((n) => note(n));
		m.channels.push(x.c);
		list.push(x.c);
		made++;
	}
	syncModes(m);
	numberAll(m);
	let zones = 0;
	const name = zone.trim().slice(0, LIMITS.name).trim();
	if (name) {
		const inIt = new Set(m.zones.filter((z) => z.name === name).flatMap((z) => z.channels));
		zones = makeZones(m, list.filter((c) => !inIt.has(c)).map((c) => ({ section: name, c })), { zones: true, mergeZones: true, zoneName: name }, note);
		numberAll(m);
	}
	return { counts: { channels: made, zones, contacts: 0 }, have, notes: [...notes].map(([code, n]) => ({ code, n })) };
}
