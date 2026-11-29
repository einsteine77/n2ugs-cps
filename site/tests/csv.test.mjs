// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The codeplug editor's CSV tables (static/js/codeplug/csv.js): parsing, export and import round trips on cpsSim's
// populated codeplug, matching rows to existing records, references by name, partial files and problems.

import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { join } from "node:path";

import { CodeplugImage, CODEPLUG_SPAN } from "../static/js/codeplug/image.js";
import { decode, encode, empty, newChannel, newContact } from "../static/js/codeplug/model.js";
import { parse, stringify, detect, exportTable, importTable, exportAll, importAll, ORDER } from "../static/js/codeplug/csv.js";
import { setKind } from "../static/js/codeplug/channelmodes.js";

const DIR = process.env.RFOUNDRY_SITE_FIXTURES || "build/site-tests";
const sim = () => decode(CodeplugImage.from(new Uint8Array(readFileSync(join(DIR, "codeplug_sim.bin"))).slice(0, CODEPLUG_SPAN)));

test("parse: quotes, doubled quotes, newlines in a field, CRLF, BOM, blank lines", () => {
	const rows = parse('﻿a,"b,c","say ""hi"""\r\n\r\n1,"two\nlines",\n');
	assert.deepEqual(rows, [["a", "b,c", 'say "hi"'], ["1", "two\nlines", ""]]);
});

test("parse: semicolon and tab files", () => {
	assert.deepEqual(parse("Name;RX\nA;438,25\n"), [["Name", "RX"], ["A", "438,25"]]);
	assert.deepEqual(parse("Name\tRX\nA\t438.25"), [["Name", "RX"], ["A", "438.25"]]);
});

test("stringify quotes what needs it and parses back", () => {
	const rows = [["a", "b,c", 'q"', " lead", "x\ny", ""]];
	assert.equal(stringify(rows), 'a,"b,c","q""",\" lead\","x\ny",\r\n');
	assert.deepEqual(parse(stringify(rows)), rows);
});

test("every table: export, import into the same codeplug, nothing changes", () => {
	const m = sim();
	const before = encode(m).bytes;
	for (const table of ORDER) {
		const text = exportTable(m, table);
		assert.equal(detect(text), table, table);
		const r = importTable(m, text);
		assert.deepEqual(r.problems, [], table);
		assert.equal(r.removed, 0, table);
		assert.equal(r.added, 0, table);
	}
	assert.deepEqual(encode(m).bytes, before);
});

test("all tables into a blank codeplug give the same records", () => {
	const m = sim();
	const files = exportAll(m).map((f) => ({ name: f.name, text: f.data }));
	const n = empty();
	const { results, skipped } = importAll(n, files);
	assert.deepEqual(skipped, []);
	for (const r of results) assert.deepEqual(r.problems, [], r.name);
	const strip = (x) => JSON.parse(JSON.stringify(x, (k, v) => (k === "base" || k === "slot" || k === "iddb" ? undefined : v)));
	// references compare by what they point at
	const view = (mm) => ({
		channels: mm.channels.map((c) => ({ ...c, contact: c.contact?.name ?? null, rxList: c.rxList?.name ?? null, aprs: c.aprs?.name ?? null })),
		zones: mm.zones.map((z) => ({ name: z.name, channels: z.channels.map((c) => c.number) })),
		contacts: mm.contacts, rxLists: mm.rxLists.map((l) => ({ ...l, contacts: l.contacts.map((c) => c.number) })),
		dtmfContacts: mm.dtmfContacts, aprs: mm.aprs,
	});
	assert.deepEqual(strip(view(n)), strip(view(m)));
	// and the blank codeplug's image decodes to the same again
	assert.deepEqual(strip(view(decode(encode(n)))), strip(view(m)));
});

test("CSV carries the per-channel always-open squelch sentinel", () => {
	const m = empty();
	const r = importTable(m, "Name,RX Frequency,Squelch\nMonitor,146.52,22\n", "channels");
	assert.deepEqual(r.problems, []);
	assert.equal(m.channels[0].squelch, 22);
	const row = parse(exportTable(m, "channels"))[1];
	assert.equal(row[parse(exportTable(m, "channels"))[0].indexOf("Squelch")], "22");
});

test("YSF channels keep their channel mode, voice fields and transmit permission in CSV and on disk", () => {
	const source = empty();
	const csv = "YSF Destination,RX Only,YSF TX DG-ID,Name,Mode,RX Frequency,YSF DT,Deviation,RX DG-ID\n"
		+ "CQCQCQ,Yes,45,Fusion,YSF,446.125,VW,Wide,17\n"
		+ "ALL,No,,Fusion DN,C4FM,146.58,DN,Narrow,3\n";
	assert.deepEqual(importTable(source, csv, "channels").problems, []);
	const imported = empty();
	assert.deepEqual(importTable(imported, exportTable(source, "channels"), "channels").problems, []);
	const channels = decode(encode(imported)).channels;
	assert.deepEqual(channels.map(({ kind, tagTx, params }) => ({ kind, tagTx, params })), [
		{ kind: 6, tagTx: false, params: { dt: 3, narrow: false, rxDgid: 17, txDgid: 45, dest: "CQCQCQ" } },
		{ kind: 6, tagTx: true, params: { dt: 2, narrow: true, rxDgid: 3, txDgid: 3, dest: "ALL" } },
	]);
});

test("A partial CSV preserves an existing YSF mode and transmit permission", () => {
	const m = empty();
	importTable(m, "Name,Mode,RX Frequency,RX Only,YSF DT,RX DG-ID\nRelay,Yaesu System Fusion,446.125,Yes,DN,17\n");
	for (const partial of ["Name,RX Frequency\nRelay,446.25\n", "Name,RX Frequency,Mode,RX Only\nRelay,446.30,,\n"]) {
		assert.deepEqual(importTable(m, partial).problems, []);
		const [c] = decode(encode(m)).channels;
		assert.equal(c.kind, 6);
		assert.equal(c.tagTx, false);
		assert.equal(c.params.dt, 2);
		assert.equal(c.params.rxDgid, 17);
	}
	const records = m.channels;
	for (const table of [undefined, "channels"]) {
		assert.throws(() => importTable(m, "Relay,446.30,YSF\n", table), { code: "not_a_table" });
		assert.equal(m.channels, records);
	}
});

test("An invalid explicit channel mode cannot create a default FM channel", () => {
	const m = empty();
	const result = importTable(m, "Name,RX Frequency,Mode\nRelay,446.125,YSF-unknown\n");
	assert.equal(result.added, 0);
	assert.equal(result.problems[0].skipped, true);
	assert.equal(m.channels.length, 0);
	assert.equal(importTable(m, "Name,RX Frequency,Mode\nRelay,446.125,FM\n").added, 1);
	assert.equal(m.channels[0].mode, "fm");
});

test("CSV carries a conventional NXDN channel instead of dropping it to FM", () => {
	const m = empty();
	const text = [
		"Name,Mode,RX Frequency (MHz),TX Frequency (MHz),NXDN Squelch,RX RAN,TX RAN,RX Only",
		"NXDN,NXDN 4800,446.08625,446.08625,Selective,9,5,No",
	].join("\n");
	const r = importTable(m, text, "channels");
	assert.deepEqual(r.problems, []);
	const c = m.channels[0];
	assert.equal(c.kind, 4);
	assert.equal(c.mode, "dmr", "the record under the NXDN tag is the safe stand-in");
	assert.equal(c.rxOnly, true);
	assert.equal(c.tagTx, true);
	assert.deepEqual(c.params, { rate9600: false, squelch: 1, rxRan: 9, txRan: 5, aes: false, keyId: 0, trunk: false, trunkAll: false, planBaseHz: 0, planSpacingHz: 0 });

	// The encoded tag comes back as NXDN, and export keeps its rate, RANs, squelch and transmit permission.
	const back = decode(encode(m));
	const b = back.channels[0];
	assert.equal(b.kind, 4);
	assert.equal(b.tagTx, true);
	assert.deepEqual(b.params, { rate9600: false, squelch: 1, rxRan: 9, txRan: 5, aes: false, keyId: 0, trunk: false, trunkAll: false, planBaseHz: 0, planSpacingHz: 0 });
	const rows = parse(exportTable(back, "channels"));
	const col = (name) => rows[0].indexOf(name);
	assert.equal(rows[1][col("Mode")], "NXDN 4800");
	assert.equal(rows[1][col("NXDN Squelch")], "Selective");
	assert.equal(rows[1][col("RX RAN")], "9");
	assert.equal(rows[1][col("TX RAN")], "5");
	assert.equal(rows[1][col("RX Only")], "No");

	// NXDN alone and the common rate names are accepted too; neither becomes an FM channel with a warning.
	for (const word of ["NXDN", "NXDN96", "NXDN 9600", "NXDN48", "NXDN 4800"]) {
		const n = empty();
		const rr = importTable(n, `Name,Mode,RX Frequency (MHz),TX Frequency (MHz)\nNXDN,${word},446.08625,446.08625\n`, "channels");
		assert.deepEqual(rr.problems, [], word);
		assert.equal(n.channels[0].kind, 4, word);
		assert.equal(n.channels[0].params.rate9600, !word.includes("48") && !word.includes("4800"), word);
	}
});

test("CSV export and import keep an existing NXDN channel's mode fields", () => {
	const m = empty();
	const c = newChannel({ number: 11, name: "NXDN", rxHz: 446086250, txHz: 446086250, rxOnly: false });
	m.channels.push(c);
	setKind(m, c, 4);
	c.params = { ...c.params, rate9600: true, squelch: 0, rxRan: 22, txRan: 22 };
	const text = exportTable(m, "channels");
	const n = empty();
	const r = importTable(n, text, "channels");
	assert.deepEqual(r.problems, []);
	assert.equal(n.channels[0].kind, 4);
	assert.equal(n.channels[0].params.rate9600, true);
	assert.deepEqual([n.channels[0].params.squelch, n.channels[0].params.rxRan, n.channels[0].params.txRan], [0, 22, 22]);
	assert.equal(n.channels[0].tagTx, true);
});

test("rows match records by number, then name; a renamed contact keeps its channels", () => {
	const m = empty();
	const tg = newContact({ number: 1, name: "TG 91", id: 91 });
	const local = newContact({ number: 2, name: "Local", id: 9 });
	m.contacts.push(tg, local);
	const ch = newChannel({ number: 1, name: "Hotspot", mode: "dmr", contact: tg });
	m.channels.push(ch);
	const r = importTable(m, "Number,Name,ID,Call Type\n1,Worldwide,91,Group\n,Local,9,Group\n,Parrot,9990,Private\n");
	assert.deepEqual([r.added, r.updated, r.removed], [1, 2, 0]);
	assert.equal(m.contacts[0], tg);
	assert.equal(tg.name, "Worldwide");
	assert.equal(ch.contact, tg);
	assert.equal(m.contacts[1], local);
	assert.equal(m.contacts[2].number, 3);
	assert.equal(m.contacts[2].type, "private");
});

test("records missing from the file are removed and their references cleared", () => {
	const m = empty();
	const a = newContact({ number: 1, name: "A", id: 1 }), b = newContact({ number: 2, name: "B", id: 2 });
	m.contacts.push(a, b);
	m.rxLists.push({ number: 1, name: "L", contacts: [a, b] });
	const ch = newChannel({ number: 1, name: "C", mode: "dmr", contact: b });
	m.channels.push(ch);
	const r = importTable(m, "Name,ID\nA,1\n");
	assert.equal(r.removed, 1);
	assert.equal(ch.contact, null);
	assert.deepEqual(m.rxLists[0].contacts, [a]);
});

test("a bad value in an existing record keeps the old one", () => {
	const m = empty();
	const ch = newChannel({ number: 1, name: "Rpt", rxHz: 444000000 });
	m.channels.push(ch);
	const r = importTable(m, "Number,Name,RX Frequency\n1,Rpt,abc\n");
	assert.equal(m.channels[0], ch);
	assert.equal(ch.rxHz, 444000000);
	assert.deepEqual(r.problems.map((p) => [p.code, !!p.skipped]), [["bad_freq", false]]);
});

test("a partial file changes only its columns", () => {
	const m = empty();
	const ch = newChannel({ number: 1, name: "Rpt", rxHz: 444000000, txHz: 449000000, rxTone: "100.0", power: 9 });
	m.channels.push(ch);
	importTable(m, "Name,RX Frequency\nRpt,444.1\n", "channels");
	assert.equal(ch.rxHz, 444100000);
	assert.equal(ch.txHz, 449000000);
	assert.equal(ch.rxTone, "100.0");
	assert.equal(ch.power, 9);
});

test("references by name, '#n' for duplicate names, and problems for unknown ones", () => {
	const m = empty();
	const c1 = newChannel({ number: 1, name: "Same" }), c2 = newChannel({ number: 2, name: "Same" }), c3 = newChannel({ number: 3, name: "Other" });
	m.channels.push(c1, c2, c3);
	m.zones.push({ name: "Z", channels: [c2, c3], slot: 0 });
	const text = exportTable(m, "zones");
	assert.match(text, /"?#2\|Other"?/);
	const r = importTable(m, 'Name,Channels\nZ,#2|other|Nope|Same\n');
	assert.deepEqual(m.zones[0].channels, [c2, c3]);
	assert.deepEqual(r.problems.map((p) => p.code), ["unknown_ref", "ambiguous_ref"]);
});

test("a name with the list separator is written as its number", () => {
	const m = empty();
	const a = newChannel({ number: 7, name: "A|B" });
	m.channels.push(a);
	m.zones.push({ name: "Z", channels: [a], slot: 0 });
	assert.match(exportTable(m, "zones"), /^Z,#7\r$/m);
	assert.deepEqual(importTable(m, exportTable(m, "zones")).problems, []);
	assert.deepEqual(m.zones[0].channels, [a]);
});

test("values: aliases, Yes/No, power names, tones, bad values reported with row and column", () => {
	const m = empty();
	const text = [
		"Channel Name;RX Freq;TX Freq;Mode;TX Power;Decode;Encode;CC;TS;RX Only;Bandwidth",
		"Simplex;446,00625;446,00625;fm;high;88,5;d23;;;yes;25",
		"Bad;abc;438.25;FM;Huge;12;D023N;;;maybe;20",
		";438.25;438.25;FM;;;;;;;",
	].join("\n");
	assert.equal(detect(text), "channels");
	const r = importTable(m, text);
	const [a] = m.channels;
	assert.equal(m.channels.length, 1);
	assert.deepEqual([a.rxHz, a.mode, a.power, a.rxTone, a.txTone, a.rxOnly, a.bw], [446006250, "fm", 9, "88.5", "D023N", true, 25]);
	// row 3 is new and its RX frequency is bad: reported and skipped; row 4 has no name
	assert.deepEqual(r.problems.map((p) => [p.row, p.column, p.code, !!p.skipped]), [
		[3, "RX Frequency (MHz)", "bad_freq", true], [3, "Power", "bad_value", false], [3, "RX Tone", "bad_tone", false],
		[3, "RX Only", "bad_bool", false], [3, "Bandwidth (kHz)", "bad_value", false], [4, "Name", "no_name", true],
	]);
	assert.deepEqual(r.unknown, []);
});

test("unknown headers are listed, and a file of no table is refused", () => {
	const m = empty();
	const r = importTable(m, "Name,ID,Favorite Color\nA,1,blue\n");
	assert.equal(r.table, "contacts");
	assert.deepEqual(r.unknown, ["Favorite Color"]);
	assert.equal(detect("Foo,Bar\n1,2\n"), null);
	assert.throws(() => importTable(m, "Foo,Bar\n1,2\n"), { code: "not_a_table" });
});

// An FM channel's signaling ID (open-firmware-cps.md 7.3.3.2; the multi-mode derivative)
test("FM signaling ID: record layout, CSV round trip, the other modes keep their own ID", async () => {
	const { encodeChannel, decodeChannel, blankChannel } = await import("../static/js/codeplug/records.js");
	// none: the bytes a channel without its own ID has
	const plain = encodeChannel(newChannel({ name: "FM" }), blankChannel());
	assert.deepEqual([plain[0x26] & 0x80, plain[0x27], plain[0x28], plain[0x29]], [0, 0x00, 0x16, 0x00]);
	assert.deepEqual([decodeChannel(plain).aniType, decodeChannel(plain).aniId], [0, 0]);
	// MDC-1200, ID 1A2B, sent at the start and the end
	const mdc = newChannel({ name: "Dispatch", rxHz: 155475000, txHz: 155475000, aniType: 1, aniSend: 3, aniId: 0x1A2B });
	const r = encodeChannel(mdc, blankChannel());
	assert.deepEqual([r[0x26] & 0x80, r[0x27], r[0x28], r[0x29]], [0x80, 0xB1, 0x1A, 0x2B]);
	const back = decodeChannel(r);
	assert.deepEqual([back.aniType, back.aniSend, back.aniDecode, back.aniId, back.dmrId], [1, 3, false, 0x1A2B, 0]);
	// the decode option is kept as it is
	r[0x27] = 0xD1;
	const dec = decodeChannel(r);
	assert.deepEqual([dec.aniSend, dec.aniDecode], [1, true]);
	assert.equal(encodeChannel(dec, r)[0x27], 0xD1);
	// a type this version doesn't know reads as none, and its bytes stay as they are (saved again, they are written back);
	// a DMR ID left on an FM channel is not a signaling ID and stays
	r[0x27] = 0x97;
	assert.deepEqual([decodeChannel(r).aniType, decodeChannel(r).dmrId], [0, 0x971A2B]);
	assert.deepEqual([...encodeChannel(decodeChannel(r), r).slice(0x27, 0x2A)], [0x97, 0x1A, 0x2B]);
	r.set([0x2F, 0x7D, 0x99], 0x27);
	const left = decodeChannel(r);
	assert.deepEqual([left.aniType, left.dmrId], [0, 0x2F7D99]);
	assert.deepEqual([...encodeChannel(left, r).slice(0x27, 0x2A)], [0x2F, 0x7D, 0x99]);
	// a kind's unit ID of 0x800000 or more reads as a signaling ID; channelmodes.js gives the bytes back as the number
	// they were (a P25 or NXDN channel keeps its unit ID there)
	const { aniByte } = await import("../static/js/codeplug/records.js");
	r.set([0x91, 0x1A, 0x2B], 0x27);
	const unit = decodeChannel(r);
	assert.deepEqual([unit.aniType, unit.aniSend, unit.dmrId], [1, 1, 0]);
	assert.equal(((aniByte(unit) << 16) | unit.aniId) >>> 0, 0x911A2B);
	// a DMR channel's ID is its own: the FM fields are not written there
	const dmr = encodeChannel({ ...mdc, mode: "dmr", dmrId: 3112345 }, blankChannel());
	assert.deepEqual([...dmr.slice(0x27, 0x2A)], [0x2F, 0x7D, 0x99]);
	assert.equal(decodeChannel(dmr).aniType, 0);

	const m = empty();
	m.channels.push({ ...mdc, number: 1 }, newChannel({ name: "FM", number: 2 }));
	const text = exportTable(m, "channels");
	const rows = parse(text);
	const col = (row, name) => row[rows[0].indexOf(name)];
	assert.deepEqual([col(rows[1], "ID Type"), col(rows[1], "Send ID"), col(rows[1], "MDC ID")], ["MDC-1200", "Both", "1A2B"]);
	assert.deepEqual([col(rows[1], "Decode ID"), col(rows[2], "Decode ID")], ["No", ""]);
	assert.deepEqual([col(rows[2], "ID Type"), col(rows[2], "Send ID"), col(rows[2], "MDC ID")], ["", "", ""]);
	const n = empty();
	assert.deepEqual(importTable(n, text).problems, []);
	assert.deepEqual([n.channels[0].aniType, n.channels[0].aniSend, n.channels[0].aniId], [1, 3, 0x1A2B]);
	assert.equal(n.channels[1].aniType, 0);
	// typed by hand: the words in any case, the ID in hex; a blank cell keeps the value
	const typed = empty();
	const ok = importTable(typed, "Name,RX Frequency (MHz),ID Type,Send ID,MDC ID\nA,155.475,mdc-1200,start,beef\nB,155.475,,,\n");
	assert.deepEqual(ok.problems, []);
	// decode alone: a channel that only listens for IDs needs none of its own
	const listen = empty();
	assert.deepEqual(importTable(listen, "Name,RX Frequency (MHz),ID Type,Decode ID\nL,155.475,MDC-1200,yes\n").problems, []);
	assert.deepEqual([listen.channels[0].aniType, listen.channels[0].aniDecode, listen.channels[0].aniSend, listen.channels[0].aniId], [1, true, 0, 0]);
	const { encodeChannel: enc, blankChannel: blank } = await import("../static/js/codeplug/records.js");
	assert.equal(enc(listen.channels[0], blank())[0x27], 0xC1);
	assert.deepEqual([typed.channels[0].aniType, typed.channels[0].aniSend, typed.channels[0].aniId], [1, 1, 0xBEEF]);
	assert.equal(typed.channels[1].aniType, 0);
	const bad = importTable(empty(), "Name,RX Frequency (MHz),ID Type,MDC ID\nX,155.475,five-tone,12345\n");
	assert.deepEqual(bad.problems.map((p) => p.code).sort(), ["bad_value", "range"]);
});

// model.encode writes a channel record only when a field it compares (CHANNEL_KEYS) differs from the image, so every
// signaling ID field has to be compared: a change to only one of them must still reach the image
test("FM signaling ID: changing any one field alone is written to the image", () => {
	const first = sim();
	const fm = first.channels.find((c) => c.mode === "fm");
	assert.ok(fm, "the simulated codeplug has an FM channel");
	Object.assign(fm, { aniType: 1, aniSend: 1, aniId: 0x1A2B });
	let img = encode(first);
	for (const change of [{ aniSend: 3 }, { aniDecode: true }, { aniId: 0xBEEF }, { aniType: 0 }]) {
		const m = decode(img);
		Object.assign(m.channels.find((c) => c.number === fm.number), change);
		const next = encode(m);
		assert.notDeepEqual(next.bytes, img.bytes, JSON.stringify(change));
		img = next;
	}
});
