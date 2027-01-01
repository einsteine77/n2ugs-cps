// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The editing model: a whole codeplug as plain objects. Records keep their number (channel 1..1024, contact
// 1..1024, list 1..76, DTMF contact 1..63, APRS configuration 1..8) so an edit rewrites only what changed. References
// are the referenced objects themselves, so deleting or renumbering a record can't leave a reference pointing at the
// wrong one; a reference to a record that isn't stored stays a plain number, as read. encode() writes the model onto
// the image it came from and touches only records whose fields changed, so an unedited codeplug round-trips byte for
// byte.

import { CodeplugImage } from "./image.js?v=703fd88836";
import {
	LIMITS, CH_SIZE, DMR_PRIV, bankBitmap, channelAddr, decodeChannel, encodeChannel, zoneLayout, decodeZone, encodeZone,
	ZONE_BITMAP, ZONE_DATA, ZONE_RECORD, CONTACTS, CONTACT_SIZE, decodeContact, encodeContact, LIST_COUNTS, LISTS,
	LIST_SIZE, decodeList, encodeList, DTMF_CONTACTS, decodeDtmf, encodeDtmf, validDtmf, APRS_BASE, APRS_SIZE,
	decodeAprs, encodeAprs, decodeGeneral, encodeGeneral, VFO, LUCZ,
} from "./records.js?v=35cfc1ecc9";
import { parseTone, nameBytes, CHANNEL_MAX_HZ } from "./fields.js?v=bf17be22b4";
import { readHeader } from "./iddb.js?v=516acbc38e";
import { decodeChannelMdc, mdcDmrId, validateChannelMdc } from "./mdctx.js?v=0279d31f35";
import { decodeMdc, withMdcContacts, encodeMdcTable, encodeMdcIddb, validateMdc } from "./mdcunits.js?v=2f7643dc8e";
import { decodeFire, encodeFire, OLD_FIRE_KEYS, validateFire } from "./firetones.js?v=868c54c298";
import { decodeIdRanges, encodeIdRanges, validateIdRanges } from "./idranges.js?v=f9fbec4b54";
import { decodeWxRooms, encodeWxRooms, validateWxRooms } from "./wxrooms.js?v=a6464a9815";
import { decodeDtmfSig, encodeDtmfSig, validateDtmfSig } from "./dtmfsig.js";
import { decodeSelcall, encodeSelcall, validateSelcall } from "./selcall.js";
import { readLinks, chainOf, listStarts, placeLists, writeLinks, LIST_RECORD, LIST_SLOTS } from "./rxchain.js";
import { decodeArea, keyValid, KEYS, RECORD_KEYS, recordValid, getValue, setValue, deleteValue, dedupe, putArea, moveArea } from "./kv.js?v=c53c22b580";
import { decodeModes, encodeModes, syncModes, setKind, removeModes, validateModes, modeAreaUse, MODE_LIMITS } from "./channelmodes.js?v=f2a90a5c1f";

import { decodeKpg, encodeKpg, syncKpg } from "./kpg.js?v=90c7db6472";
import { decodeContactModes, encodeContactModes, idOutOfRange, decodeContactSystems, encodeContactSystems } from "./contactmodes.js?v=2e9d6f03ba";
import { decodeNxdnAlias, encodeNxdnAlias } from "./nxdnalias.js?v=b0caf8d6a9";
import { decodeFolders, encodeFolders } from "./contactfolders.js?v=682c5c42c6";
import { decodeScans, encodeScans, scanEntries, tidyScanLists, LISTS_MAX as SCAN_LISTS_MAX, CHANNELS_MAX as SCAN_CHANNELS_MAX } from "./scanlists.js?v=d1a6c1bbb1";

const REFS = ["contact", "rxList", "aprs"];

export function decode(image) {
	const b = image.bytes;
	const m = {
		general: decodeGeneral(b),
		channels: [], vfo: [], zones: [], contacts: [], rxLists: [], dtmfContacts: [], aprs: [], systems: [], scanLists: [], fireTones: [], mdcUnits: [], mdcTable: [], wxRooms: [],
		iddb: readHeader(b),
		base: image,
	};
	for (let n = 1; n <= LIMITS.contacts; n++) {
		const c = decodeContact(b.subarray(CONTACTS + (n - 1) * CONTACT_SIZE, CONTACTS + n * CONTACT_SIZE));
		if (c) m.contacts.push({ number: n, ...c });
	}
	// N2UGS: a list of more than 32 continues in other slots (rxchain.js, key 0x7E08): one entry, its slots' contacts
	const listUsed = (n) => n >= 1 && n <= LIMITS.rxLists && b[LIST_COUNTS + n - 1] !== 0 && b[LIST_COUNTS + n - 1] !== 0xFF;
	const listSlot = (n) => decodeList(b.subarray(LISTS + (n - 1) * LIST_SIZE, LISTS + n * LIST_SIZE), b[LIST_COUNTS + n - 1]);
	const links = readLinks(b);
	for (const n of listStarts(links, listUsed)) {
		const slots = chainOf(links, listUsed, n);
		const l = listSlot(n);
		const ids = slots.flatMap((s, i) => (i ? listSlot(s).contacts : l.contacts));
		const x = { number: n, name: l.name, contacts: ids.map((id) => find(m.contacts, id)) };
		if (slots.length > 1) x.cont = slots.slice(1);
		m.rxLists.push(x);
	}
	for (let n = 1; n <= LIMITS.aprs; n++) {
		const a = decodeAprs(b.subarray(APRS_BASE + (n - 1) * APRS_SIZE, APRS_BASE + n * APRS_SIZE));
		if (a) m.aprs.push({ number: n, ...a });
	}
	for (let n = 1; n <= LIMITS.dtmfContacts; n++) {
		const d = decodeDtmf(b.subarray(DTMF_CONTACTS + (n - 1) * 32, DTMF_CONTACTS + n * 32));
		if (d) m.dtmfContacts.push({ number: n, ...d });
	}
	for (let n = 1; n <= LIMITS.channels; n++) {
		if (!channelUsed(b, n)) continue;
		const c = decodeChannel(b.subarray(channelAddr(n), channelAddr(n) + CH_SIZE), true);
		if (c) m.channels.push(linkRefs(m, { number: n, ...c }));
	}
	decodeModes(m, b);
	decodeChannelMdc(m);	// N2UGS: an FM channel's MDC-1200 PTT ID (after the kinds: theirs is a unit ID)
	for (const a of VFO) {
		const c = decodeChannel(b.subarray(a, a + CH_SIZE));
		m.vfo.push(c ? linkRefs(m, c) : null);
	}
	const per = zoneLayout(b);
	const rec = 16 + 2 * per;
	for (let slot = 0; slot < LIMITS.zones; slot++) {
		if (!(b[ZONE_BITMAP + (slot >> 3)] & (1 << (slot & 7)))) continue;
		const r = b.subarray(ZONE_DATA + slot * rec, ZONE_DATA + (slot + 1) * rec);
		if (r[0] === 0x00 || r[0] === 0xFF) continue;
		const z = decodeZone(r, per);
		m.zones.push({ name: z.name, channels: z.channels.map((x) => find(m.channels, x)), slot });
	}
	decodeHideTg(m, b);	// W2WFP
	decodeFire(m, b);	// N2UGS: fire tone departments and the channels that watch them
	decodeIdRanges(m, b);	// N2UGS: names for spans of unit IDs
	decodeWxRooms(m, b);	// N2UGS: WIRES-X favorite rooms
	decodeDtmfSig(m, b);	// N2UGS: DTMF signaling (settings area key 0x7E06)
	decodeSelcall(m, b);	// N2UGS: five-tone SelCall (settings area key 0x7E09)
	decodeKpg(m, b);	// W2WFP: systems, personalities, linked copies
	decodeScans(m, b);	// W2WFP: scan lists, and the list each zone scans
	decodeContactModes(m, b);	// W2WFP: each contact's mode
	decodeContactSystems(m, b);	// W2WFP: each contact's trunked system
	decodeFolders(m, b);	// W2WFP: talkgroup and contact folders, radios' zones, channels' contact lists
	decodeNxdnAlias(m, b);	// W2WFP: the NXDN alias
	decodeMdc(m, b);	// N2UGS: MDC-1200 unit names leave the contacts for their own table (last: after every use of the contacts)
	return m;
}

export function empty() {
	return decode(CodeplugImage.blank());
}

// The names of the channels an image stores, by number
function channelNames(b) {
	const out = new Map();
	for (let n = 1; n <= LIMITS.channels; n++) {
		if (!channelUsed(b, n)) continue;
		const c = decodeChannel(b.subarray(channelAddr(n), channelAddr(n) + CH_SIZE), true);
		if (c) out.set(n, c.name);
	}
	return out;
}

function channelUsed(b, n) {
	const bank = Math.floor((n - 1) / 128), k = (n - 1) % 128;
	return (b[bankBitmap(bank) + (k >> 3)] & (1 << (k & 7))) !== 0;
}

function find(list, n) {
	return list.find((x) => x.number === n) || n;
}

function linkRefs(m, c) {
	c.contact = c.contact ? find(m.contacts, c.contact) : null;
	c.rxList = c.rxList ? find(m.rxLists, c.rxList) : null;
	c.aprs = c.aprs ? find(m.aprs, c.aprs) : null;
	return c;
}

// The number a reference stands for: the object's, a dangling number as read, or 0
export function refNumber(x) {
	return x == null ? 0 : typeof x === "number" ? x : x.number || 0;
}

// Every record of a table without a number, or with one another record already has, gets the lowest free number
// (avoid: numbers to leave for last, N2UGS: a long RX group list's continuation slots, so it keeps them)
export function assignNumbers(list, max, avoid = null) {
	const taken = new Set();
	const todo = [];
	for (const x of list) {
		if (Number.isInteger(x.number) && x.number >= 1 && x.number <= max && !taken.has(x.number)) taken.add(x.number);
		else todo.push(x);
	}
	let n = 1;
	for (const x of todo) {
		while (taken.has(n) || (avoid && avoid.has(n) && n <= max)) n++;
		if (n > max && avoid) {
			// only the avoided ones left: take the lowest of those
			n = [...avoid].filter((a) => !taken.has(a)).sort((a, b) => a - b)[0] ?? max + 1;
		}
		x.number = n <= max ? n : null;
		taken.add(n);
	}
}

export function numberAll(m) {
	assignNumbers(m.channels, LIMITS.channels);
	assignNumbers(m.contacts, LIMITS.contacts);
	assignNumbers(m.rxLists, LIMITS.rxLists, new Set(m.rxLists.flatMap((l) => (l.number ? l.cont ?? [] : []))));
	assignNumbers(m.dtmfContacts, LIMITS.dtmfContacts);
	assignNumbers(m.aprs, LIMITS.aprs);
	assignNumbers(m.systems ??= [], MODE_LIMITS.systems);
	assignNumbers(m.scanLists ??= [], SCAN_LISTS_MAX);	// W2WFP: a new scan list's number (w2wfp.md 18.2)
}

function same(a, b, keys) {
	if (!a) return false;
	return keys.every((k) => a[k] === b[k] || (typeof a[k] === "number" && Math.abs(a[k] - b[k]) < 0.00005));
}

const CHANNEL_KEYS = [
	"name", "rxHz", "txHz", "mode", "power", "tot", "rxTone", "txTone", "bw", "rxOnly", "allSkip", "zoneSkip", "vox",
	"squelch", "colorCode", "timeslot", "contact", "rxList", "aprs", "dmrId", "dmrPrivacy", "dmrPrivacyKey", "noBeep", "noEco", "dmo", "roam",
	"aliasTs1", "aliasTs2", "useLocation", "lat", "lon", "sfr", "sfrA", "sfrB", "toneBurst", "ctcssTail", "acceptBadCrc",
];

function flatChannel(c) {
	const dmr = c.mode === "dmr" && !c.kind;
	const privacy = dmr ? (c.dmrPrivacy ?? (c.dmrAesKid ? DMR_PRIV.aes : 0)) || undefined : undefined;
	const out = { ...c, ctcssTail: c.ctcssTail || 0, dmrId: mdcDmrId(c), dmrPrivacy: privacy, dmrPrivacyKey: privacy ? c.dmrPrivacyKey ?? c.dmrAesKid ?? 0 : undefined };
	// The record holds 10 Hz steps. dPMR and AUTO keep the last 5 Hz in their tag (channelmodes.js), others round it
	for (const k of ["rxHz", "txHz"]) if (out[k] % 10 === 5) out[k] += c.kind === 10 || c.kind === 11 ? -5 : 5;
	delete out.dmrAesKid;
	for (const k of REFS) out[k] = refNumber(c[k]);
	return out;
}

function putChannel(r, c, memory = false) {
	const flat = flatChannel(c);
	if (!same(decodeChannel(r, memory), flat, CHANNEL_KEYS)) encodeChannel(flat, r, memory);
}

// The model written onto a copy of the image it was decoded from: the new image
// N2UGS: the MDC-1200 units are saved as private contacts, with the zone list table after the rest
export function encode(m) {
	return withMdcContacts(m, (plan) => {
		const img = encodeAll(m);
		encodeMdcTable(img.bytes, plan);
		encodeMdcIddb(img, plan, m);
		return img;
	});
}

function encodeAll(m) {
	numberAll(m);
	const img = m.base.clone();
	const b = img.bytes;
	moveArea(b);	// N2UGS: W2WFP's keys under their new numbers (kv.js moveOldKeys) before anything else is written

	// Channels: records first, then the in-use bitmaps. A channel of a kind keeps its safe stand-in record
	syncKpg(m);	// W2WFP: linked copies follow their personalities, systems' shared settings
	syncModes(m);
	const bits = new Uint8Array(LIMITS.channels / 8);
	for (const c of m.channels) {
		if (!c.number) continue;
		bits[(c.number - 1) >> 3] |= 1 << ((c.number - 1) & 7);
		putChannel(b.subarray(channelAddr(c.number), channelAddr(c.number) + CH_SIZE), c, true);
	}
	for (let bank = 0; bank < 8; bank++) b.set(bits.subarray(bank * 16, bank * 16 + 16), bankBitmap(bank));
	encodeHideTg(m, b);
	encodeKpg(m, b);
	encodeScans(m, b);	// W2WFP: scan lists, after the channels have their numbers
	encodeContactModes(m, b);	// W2WFP: each contact's mode, after the contacts have their numbers
	encodeContactSystems(m, b);	// W2WFP: each contact's trunked system
	encodeFolders(m, b, LIMITS);	// W2WFP: folders, zones, contact lists
	encodeNxdnAlias(m, b);	// W2WFP: the NXDN alias
	m.vfo.forEach((c, i) => c && putChannel(b.subarray(VFO[i], VFO[i] + CH_SIZE), c));

	// Zones: packed into slots 0..n-1 in model order, the 80-channel layout. A 16-channel table is rewritten whole
	const per = zoneLayout(b);
	if (per !== 80 && m.zones.length) b.fill(0, ZONE_DATA, ZONE_DATA + LIMITS.zones * ZONE_RECORD);
	const zones = m.zones.slice(0, LIMITS.zones);
	zones.forEach((z, slot) => {
		const r = b.subarray(ZONE_DATA + slot * ZONE_RECORD, ZONE_DATA + (slot + 1) * ZONE_RECORD);
		const want = { name: z.name, channels: z.channels.map(refNumber).filter((n) => n) };
		const have = per === 80 ? decodeZone(r, 80) : null;
		if (!have || have.name !== want.name || have.channels.join() !== want.channels.join()) encodeZone(want, r);
		z.slot = slot;
	});
	for (let slot = 0; slot < LIMITS.zones; slot++) {
		const a = ZONE_BITMAP + (slot >> 3), bit = 1 << (slot & 7);
		b[a] = slot < zones.length ? b[a] | bit : b[a] & ~bit;
	}

	// Contacts: a number without a contact is erased, as the radio deletes one
	const contacts = new Map(m.contacts.filter((c) => c.number).map((c) => [c.number, c]));
	for (let n = 1; n <= LIMITS.contacts; n++) {
		const r = b.subarray(CONTACTS + (n - 1) * CONTACT_SIZE, CONTACTS + n * CONTACT_SIZE);
		const c = contacts.get(n), have = decodeContact(r);
		if (c && !same(have, c, ["name", "id", "type", "timeslot"])) encodeContact(c, r);
		else if (!c && have) r.fill(0xFF);
	}

	// RX group lists: the record, then the count that makes it visible. N2UGS: a list of more than 32 takes
	// continuation slots (rxchain.js), the ones it had when still free, and the links say where it goes on
	const placed = m.rxLists.filter((l) => l.number).map((l) => ({ l, number: l.number, cont: l.cont,
		ids: l.contacts.map(refNumber).filter((x) => x).slice(0, LIMITS.rxListContacts) }));
	const { plan } = placeLists(placed);
	const lists = new Map();
	for (const p of placed) {
		const slots = plan.get(p.number);
		slots.forEach((s, i) => lists.set(s, { name: p.l.name, ids: p.ids.slice(i * LIST_RECORD, (i + 1) * LIST_RECORD) }));
		if (slots.length > 1) p.l.cont = slots.slice(1);
		else delete p.l.cont;
	}
	for (let n = 1; n <= LIMITS.rxLists; n++) {
		const r = b.subarray(LISTS + (n - 1) * LIST_SIZE, LISTS + n * LIST_SIZE);
		const l = lists.get(n), count = b[LIST_COUNTS + n - 1];
		if (!l) {
			if (count !== 0 && count !== 0xFF) b[LIST_COUNTS + n - 1] = 0;
			continue;
		}
		const want = { name: l.name, contacts: l.ids };
		const have = count !== 0 && count !== 0xFF ? decodeList(r, count) : null;
		if (!have || have.name !== want.name || have.contacts.join() !== want.contacts.join()) {
			encodeList(want, r);
			b[LIST_COUNTS + n - 1] = want.contacts.length + 1;
		}
	}

	writeLinks(b, plan);	// N2UGS: settings area key 0x7E08, only when the links changed

	const dtmf = new Map(m.dtmfContacts.filter((d) => d.number).map((d) => [d.number, d]));
	for (let n = 1; n <= LIMITS.dtmfContacts; n++) {
		const r = b.subarray(DTMF_CONTACTS + (n - 1) * 32, DTMF_CONTACTS + n * 32);
		const d = dtmf.get(n), have = decodeDtmf(r);
		if (d && !same(have, d, ["name", "code"])) encodeDtmf(d, r);
		else if (!d && have) r[0] = 0xFF;
	}

	const aprs = new Map(m.aprs.filter((a) => a.number).map((a) => [a.number, a]));
	for (let n = 1; n <= LIMITS.aprs; n++) {
		const r = b.subarray(APRS_BASE + (n - 1) * APRS_SIZE, APRS_BASE + n * APRS_SIZE);
		const a = aprs.get(n), have = decodeAprs(r);
		const keys = ["name", "ssid", "lat", "lon", "path1", "path2", "symTable", "symCode", "comment", "txHz", "baud300",
			"useFixed", "qsy", "silent", "ambiguity"];
		if (a && !same(have, a, keys)) encodeAprs(a, r);
		else if (!a && have) r[0] = 0xFF;
	}

	encodeGeneral(m.general, b);
	// the modes' records after the records they name (channel-modes.md 2.4: the record first, then its tag)
	encodeModes(m, b, () => channelNames(m.base.bytes));
	encodeFire(m, b);	// N2UGS: the old color boot image's area holds the fire tones (after the channels' numbers)
	encodeIdRanges(m, b);	// N2UGS
	encodeWxRooms(m, b);	// N2UGS: WIRES-X favorite rooms (settings area key 0x7E05)
	encodeDtmfSig(m, b);	// N2UGS: DTMF signaling (settings area key 0x7E06)
	encodeSelcall(m, b);	// N2UGS: five-tone SelCall (settings area key 0x7E09)
	fixLucz(b, m);
	return img;
}

// The last used channel of each zone (7.3.10) must stay inside the zone; All Channels' must be a stored channel
function fixLucz(b, m) {
	if (String.fromCharCode(...b.subarray(LUCZ, LUCZ + 4)) !== "LUCZ") return;
	m.zones.forEach((z, slot) => {
		if (b[LUCZ + 4 + slot] >= z.channels.length) b[LUCZ + 4 + slot] = 0;
	});
	const all = b[LUCZ + 72] | (b[LUCZ + 73] << 8);
	if (!m.channels.some((c) => c.number === all + 1)) {
		b[LUCZ + 72] = 0;
		b[LUCZ + 73] = 0;
	}
}

// --- Editing helpers ---

export function newChannel(fields = {}) {
	return {
		number: null, name: "", rxHz: 446006250, txHz: 446006250, mode: "fm", power: 0, tot: 0, rxTone: "",
		txTone: "", bw: 12.5, rxOnly: false, allSkip: false, zoneSkip: false, hideTg: false, vox: false, squelch: 0, colorCode: 1,
		timeslot: 1, contact: null, rxList: null, aprs: null, dmrId: 0, noBeep: false, noEco: false, dmo: false,
		roam: false, aliasTs1: 0, aliasTs2: 0, useLocation: false, lat: 0, lon: 0, sfr: false, sfrA: 0, sfrB: 0,
		toneBurst: false, ctcssTail: 0, acceptBadCrc: false, mdcTx: 0, mdcDecode: false, mdcId: 0, dtmfTx: 0, dtmfDecode: false, dtmfSelcall: false, sel5: 0, sel5Show: true, fireMute: 0, kind: 0, w2sys: -1, w2link: null, ...fields,
	};
}

export function newContact(fields = {}) {
	return { number: null, name: "", id: 0, type: "group", timeslot: 0, ...fields };
}

// Remove records and every reference to them
export function remove(m, table, items) {
	const gone = new Set(items);
	m[table] = m[table].filter((x) => !gone.has(x));
	removeModes(m, table, gone);
	if (table === "channels") {
		for (const z of m.zones) z.channels = z.channels.filter((c) => !gone.has(c));
		tidyScanLists(m, gone);	// W2WFP: and from every scan list
	} else if (table === "contacts") {
		for (const c of [...m.channels, ...m.vfo]) if (c && gone.has(c.contact)) c.contact = null;
		for (const l of m.rxLists) l.contacts = l.contacts.filter((c) => !gone.has(c));
	} else if (table === "rxLists") {
		for (const c of [...m.channels, ...m.vfo]) if (c && gone.has(c.rxList)) c.rxList = null;
	} else if (table === "aprs") {
		for (const c of [...m.channels, ...m.vfo]) if (c && gone.has(c.aprs)) c.aprs = null;
	} else if (table === "fireTones") {
		for (const c of m.channels) if (c.fire?.some((d) => gone.has(d))) c.fire = c.fire.filter((d) => !gone.has(d));
	}
}

// --- Receive-only bands ---

// DM-32UV uses the analog channel receiver for 66–88 MHz, the broadcast tuner above 88 MHz, and AM in the air band.
export const AIR_HZ = [108000000, 137000000], BCAST_HZ = [88000000, 108000000];
// N2UGS: past the band table the radio receives only, every mode, while Tools > RX past bands is On (the firmware's
// board.c rx_ext rows: 16–65, 174–400 and 480–1120 MHz). 220–230 MHz stays out: the firmware keeps it a TX band.
// The transmit bands stay 136–174 and 400–480 MHz: nothing here opens a TX range
export const RX_TOP_HZ = CHANNEL_MAX_HZ;
export const RX_EXT_HZ = [[16000000, 65000000], [174000010, 219999990], [230000010, 399999990], [480000010, RX_TOP_HZ]];
// 240–270 MHz (UHF satellite) is received with the switch Off too
export const needsRxExt = (hz) => listenBand(hz) === "ext" && !(hz >= 240000000 && hz <= 270000000);
export function listenBand(hz) {
	if (hz >= 66000000 && hz <= BCAST_HZ[0]) return "low_fm";
	if (hz >= AIR_HZ[0] && hz < AIR_HZ[1]) return "air";
	if (hz > BCAST_HZ[0] && hz < BCAST_HZ[1]) return "bcast";
	if (RX_EXT_HZ.some(([lo, hi]) => hz >= lo && hz <= hi)) return "ext";
	return null;
}

export function applyLowFm(m, c) {
	if (listenBand(c.rxHz) !== "low_fm") return;
	setKind(m, c, 0, "fm");
	c.rxOnly = true;
	c.txHz = c.rxHz;
}

// --- Validation ---

// Problems as {level: "error" | "warning", table, item, field, code, params}; the page words them
export function validate(m, { bands = null, features = null } = {}) {
	const out = [];
	const err = (table, item, field, code, params = {}) => out.push({ level: "error", table, item, field, code, params });
	const warn = (table, item, field, code, params = {}) => out.push({ level: "warning", table, item, field, code, params });
	const g = m.general;
	if (!g.dmrId) warn("general", null, "dmrId", "no_dmr_id");
	else if (g.dmrId > 0xFFFFFF) err("general", null, "dmrId", "id_range");
	if (g.radioName.length > LIMITS.radioName) err("general", null, "radioName", "too_long", { max: LIMITS.radioName });
	// the settings area's keys (codeplug-settings.md 3): null is an absent key
	const areaKeys = KEYS.filter((row) => g[row.name] != null);
	for (const row of areaKeys) {
		if (!keyValid(row, g[row.name])) err("general", null, row.name, "range", { min: row.min, max: row.max });
	}
	const recKeys = RECORD_KEYS.filter((row) => g[row.name] != null);
	for (const row of recKeys) {
		if (!recordValid(row, g[row.name])) err("general", null, row.name, "sig_range", { hz: 3400, ms: 900 });
	}
	// an area of a version the editor doesn't know reads as empty and is never written: a value set here is lost
	if (recKeys.length && m.base && decodeArea(m.base.bytes).state === "newer")
		err("general", null, recKeys[0].name, "settings_area_newer");
	if (areaKeys.length && m.base && decodeArea(m.base.bytes).state === "newer") warn("general", null, areaKeys[0].name, "settings_area_newer");

	const counts = [["channels", LIMITS.channels], ["contacts", LIMITS.contacts], ["rxLists", LIMITS.rxLists],
		["zones", LIMITS.zones], ["dtmfContacts", LIMITS.dtmfContacts], ["aprs", LIMITS.aprs]];
	for (const [t, max] of counts) if (m[t].length > max) err(t, null, null, "too_many", { max, count: m[t].length });
	// N2UGS: MDC-1200 units take contact slots
	const asContacts = (m.mdcUnits ?? []).filter((u) => u.contact).length;
	const slots = m.contacts.length + asContacts;
	if (asContacts && slots > LIMITS.contacts) err("mdcUnits", null, null, "mdc_contacts_full", { max: LIMITS.contacts, count: slots });
	validateMdc(m, err, warn);
	validateChannelMdc(m, err, warn);

	let extCount = 0;
	for (const c of m.channels) {
		if (!c.name) err("channels", c, "name", "no_name");
		if (c.name.length > LIMITS.name) err("channels", c, "name", "too_long", { max: LIMITS.name });
		for (const f of ["rxHz", "txHz"]) {
			if (!(c[f] > 0 && c[f] <= RX_TOP_HZ)) err("channels", c, f, "bad_freq");
			else if (bands && listenBand(c[f]) !== "low_fm" && listenBand(c[f]) !== "ext" &&
				!bands.some(([lo, hi]) => c[f] >= lo && c[f] <= hi)) warn("channels", c, f, "out_of_band");
		}
		for (const f of ["rxTone", "txTone"]) if (parseTone(c[f]) === null) err("channels", c, f, "bad_tone");
		if (c.colorCode < 0 || c.colorCode > 15) err("channels", c, "colorCode", "range", { min: 0, max: 15 });
		if (c.mode === "dmr" && !c.kind && !c.contact && !c.rxOnly) warn("channels", c, "contact", "no_contact");
		const band = listenBand(c.rxHz);
		// A channel of a kind keeps a safe stand-in record (an AM channel stands in as DMR, receive only),
		// so its base record's mode is not its real mode: only a plain DMR channel warns here. The no_contact
		// rule above already guards on kind the same way.
		if (band && band !== "ext" && c.mode === "dmr" && !c.kind) warn("channels", c, "mode", `listen_dmr_${band}`);
		const txBand = listenBand(c.txHz);
		if ((band === "low_fm" || txBand === "low_fm") && !c.rxOnly)
			warn("channels", c, "rxOnly", "listen_tx_low_fm");
		// N2UGS: past the bands the radio never transmits: such a TX frequency can't be saved
		else if ((band === "ext" || txBand === "ext") && !c.rxOnly) err("channels", c, "rxOnly", "listen_tx_ext");
		else if (txBand && !c.rxOnly) warn("channels", c, "rxOnly", `listen_tx_${txBand}`);
		if (needsRxExt(c.rxHz)) extCount++;
		for (const k of REFS) if (typeof c[k] === "number") warn("channels", c, k, "dangling", { number: c[k] });
		if (c.dmrId > 0xFFFFFF) err("channels", c, "dmrId", "id_range");
	}
	// the radio-wide switch lives in the radio, not the codeplug: say once that these channels need it
	if (extCount) warn("channels", m.channels.find((c) => needsRxExt(c.rxHz)), "rxHz", "rx_ext_on", { n: extCount });
	const names = new Map();
	for (const c of m.channels) names.set(c.name, (names.get(c.name) || 0) + 1);
	for (const c of m.channels) if (c.name && names.get(c.name) > 1) warn("channels", c, "name", "duplicate");

	for (const z of m.zones) {
		if (!z.name) err("zones", z, "name", "no_name");
		if (z.name.length > LIMITS.name) err("zones", z, "name", "too_long", { max: LIMITS.name });
		if (z.channels.length > LIMITS.zoneChannels) err("zones", z, "channels", "too_many", { max: LIMITS.zoneChannels, count: z.channels.length });
		if (!z.channels.length) warn("zones", z, "channels", "empty");
	}
	for (const c of m.contacts) {
		if (!c.name) err("contacts", c, "name", "no_name");
		if (c.name.length > LIMITS.name) err("contacts", c, "name", "too_long", { max: LIMITS.name });
		if (c.type !== "all" && !(c.id >= 1 && c.id <= 0xFFFFFF)) err("contacts", c, "id", "id_range");
		else {
			const r = idOutOfRange(c);	// W2WFP: an NXDN or P25 contact's ID in its mode's range (w2wfp.md 20)
			if (r) err("contacts", c, "id", "id_mode_range", { min: r[0], max: r[1], mode: (c.mode ?? "any").toUpperCase() });
		}
	}
	for (const l of m.rxLists) {
		if (!l.name) err("rxLists", l, "name", "no_name");
		if (l.contacts.length > LIMITS.rxListContacts) err("rxLists", l, "contacts", "too_many", { max: LIMITS.rxListContacts, count: l.contacts.length });
	}
	// N2UGS: lists of more than 32 take extra list slots; every list's slots together must fit the 76
	const listSlots = m.rxLists.reduce((n, l) => n + Math.max(1, Math.ceil(Math.min(l.contacts.length, LIMITS.rxListContacts) / LIST_RECORD)), 0);
	if (listSlots > LIST_SLOTS) {
		const long = m.rxLists.find((l) => l.contacts.length > LIST_RECORD) ?? null;
		err("rxLists", long, "contacts", "rx_list_slots", { max: LIST_SLOTS, count: listSlots });
	}
	for (const d of m.dtmfContacts) {
		if (!d.name) err("dtmfContacts", d, "name", "no_name");
		if (!validDtmf(d.code)) err("dtmfContacts", d, "code", "bad_dtmf");
	}
	for (const a of m.aprs) {
		if (!a.name) err("aprs", a, "name", "no_name");
		if (a.name.length > LIMITS.aprsName) err("aprs", a, "name", "too_long", { max: LIMITS.aprsName });
		if (a.comment.length > LIMITS.aprsComment) err("aprs", a, "comment", "too_long", { max: LIMITS.aprsComment });
	}
	// W2WFP (docs/spec/w2wfp.md 18): scan lists. A priority channel outside its list is never checked, and a reference to
	// a channel the codeplug doesn't store (another tool's) is never scanned
	for (const l of m.scanLists ?? []) {
		if (!l.name) err("scanLists", l, "name", "no_name");
		if (nameBytes(l.name) > LIMITS.name) err("scanLists", l, "name", "too_long", { max: LIMITS.name });
		if (!l.channels.length) err("scanLists", l, "channels", "scan_empty");
		if (l.channels.length > SCAN_CHANNELS_MAX) err("scanLists", l, "channels", "too_many", { max: SCAN_CHANNELS_MAX, count: l.channels.length });
		for (const c of l.channels) if (typeof c === "number") err("scanLists", l, "channels", "scan_gone", { number: c });
		// W2WFP (w2wfp.md 18.3): the radio tunes a stop by its zone, so a channel no zone holds is passed over
		for (const c of l.channels) {
			if (typeof c !== "number" && !m.zones.some((z) => z.channels.includes(c))) {
				warn("scanLists", l, "channels", "scan_no_zone", { name: c.name });
			}
		}
		for (const [field, p] of [["p1", l.p1], ["p2", l.p2]]) {
			if (!p || p.kind === "none" || p.kind === undefined) continue;
			if (p.kind !== "channel") continue;	// the selected channel: whatever the radio is on
			if (!p.ch) err("scanLists", l, field, "scan_priority");
			else if (typeof p.ch === "number") err("scanLists", l, field, "scan_gone", { number: p.ch });
			else if (!l.channels.includes(p.ch)) err("scanLists", l, field, "scan_priority");
		}
	}
	for (const z of m.zones) {
	}
	validateFire(m, err, warn);	// N2UGS
	validateIdRanges(m, err, warn);	// N2UGS
	validateWxRooms(m, err, warn);	// N2UGS
	validateDtmfSig(m, err, warn);	// N2UGS
	validateSelcall(m, err, warn);	// N2UGS
	validateModes(m, err, warn, { features, baseNames: () => (m.base ? channelNames(m.base.bytes) : new Map()) });
	// The settings area's size (kv.js encodeArea throws "codeplug settings area full"): the lists' keys are counted with
	// every other family's, so a codeplug that grew past its sector is a Problem before the save fails
	if (m.base && decodeArea(m.base.bytes).state !== "newer") {
		const use = modeAreaUse(m, m.base.bytes, () => channelNames(m.base.bytes), (entries) => fireEntries(m, scanEntries(m, entries)));
		if (use.used > use.max) warn("general", null, null, "settings_area_full", { used: use.used, max: use.max });
	}
	return out;
}

// N2UGS: the keys the next save drops (the removed zone colors), not counted against the settings area
function fireEntries(m, entries) {
	return entries.filter((e) => !OLD_FIRE_KEYS.includes(e.key));
}

// W2WFP (docs/spec/w2wfp.md 4): the channels that hide the talkgroup in simple mode, a bitmap in the settings area
// (key 0x7D06): bit n - 1 is channel n. Read into each channel's hideTg; written only when it changed, and removed when
// no channel hides it
export const W2_HIDE_TG = 0x7D06;

export function decodeHideTg(m, b) {
	const v = getValue(decodeArea(b).entries, W2_HIDE_TG);
	for (const c of m.channels) {
		const i = c.number - 1;
		c.hideTg = !!v && i >= 0 && (i >> 3) < v.length && ((v[i >> 3] >> (i & 7)) & 1) === 1;
	}
}

function encodeHideTg(m, b) {
	const bits = new Uint8Array(LIMITS.channels / 8);
	for (const c of m.channels) if (c.number && c.hideTg) bits[(c.number - 1) >> 3] |= 1 << ((c.number - 1) & 7);
	let n = bits.length;
	while (n > 0 && bits[n - 1] === 0) n--;
	const want = bits.slice(0, n);
	const area = decodeArea(b);
	const have = getValue(area.entries, W2_HIDE_TG);
	if ((have == null && n === 0) || (have != null && have.length === n && have.every((x, i) => x === want[i]))) return;
	if (area.state === "newer") return;
	const entries = dedupe(area.entries);
	putArea(b, n === 0 ? deleteValue(entries, W2_HIDE_TG) : setValue(entries, W2_HIDE_TG, want));
}
