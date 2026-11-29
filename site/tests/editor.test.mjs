// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The Codeplug Editor's record forms (static/js/editor/views.js): what a field shows and what typing into it stores.
// Run with site/tests/run.sh.

import { test } from "node:test";
import assert from "node:assert/strict";

import { bulkColumns, channelForm, columns, parseAreaKey } from "../static/js/editor/views.js";
import { empty, newChannel } from "../static/js/codeplug/model.js";
import { DMR_PRIV } from "../static/js/codeplug/records.js";
import { KEY_ALGS } from "../static/js/codeplug/channelmodes.js";
import { KEYS } from "../static/js/codeplug/kv.js";
import { Grid } from "../static/js/editor/grid.js";

const t = (k) => (k === "editor.tot.default" ? "Radio Default" : k);
const field = (key) => channelForm(empty(), t).find((f) => f.key === key);

test("channel squelch: explicit zero is distinct from the radio default and carries a noise warning", () => {
	const f = field("squelch");
	const opts = f.options({});
	assert.deepEqual(opts.slice(0, 3).map(([v]) => v), [0, 22, 1]);
	assert.equal(opts.at(-1)[0], 21);
	assert.equal(opts[1][1], "editor.squelch.open");
	const note = channelForm(empty(), t).find((x) => x.key === "squelchOpen");
	assert.equal(note.text(null, { squelch: 22 }), "editor.squelch.open_help");
	assert.equal(note.text(null, { squelch: 0 }), "");
});

test("channel TX timeout: 0 shows as the radio default, the rest in the 15 s steps the record stores", () => {
	const f = field("tot");
	assert.equal(f.format(0), "Radio Default");
	assert.equal(f.format(180), "180");
	const typed = (s) => {
		const r = { tot: 99 };
		return f.parse(r, "tot", s) ?? r.tot;
	};
	for (const s of ["", " ", "0", "Radio Default", "radio default", "default"]) assert.equal(typed(s), 0, JSON.stringify(s));
	assert.deepEqual(["1", "15", "16", "180", "3825"].map(typed), [15, 15, 30, 180, 3825]);
	for (const s of ["3826", "-5", "1.5", "3 min", "off"]) assert.equal(typed(s), "editor.err.tot", s);
});

test("an RX frequency in the air band or the broadcast band makes the channel RX only and names the band", () => {
	const freqs = channelForm(empty(), t).find((f) => f.key === "freqs").fields;
	const rx = freqs.find((f) => f.key === "rxHz");
	const typed = (s) => {
		const r = { rxHz: 446006250, txHz: 446006250, rxOnly: false };
		rx.parse(r, "rxHz", s);
		return r.rxOnly;
	};
	assert.deepEqual(["118.1", "98.5", "136.975", "145.5", "107.9"].map(typed), [true, true, true, false, true]);
	// TX goes to RX there, so no stray TX frequency stays behind; elsewhere TX is left as it was
	const tx = (s) => {
		const r = { rxHz: 446006250, txHz: 446006250, rxOnly: false };
		rx.parse(r, "rxHz", s);
		return r.txHz;
	};
	assert.deepEqual(["118.1", "145.5"].map(tx), [118100000, 446006250]);
	// the form's TX box and the RX/TX buttons are locked to RX while RX is in such a band
	const txField = freqs.find((f) => f.key === "txHz");
	const pair = channelForm(empty(), t).find((f) => f.key === "freqs");
	assert.equal(txField.follows, "rxHz");
	assert.deepEqual(["121.5", "462.5625"].map((v) => [txField.disabled(null, () => v), pair.disabled(null, () => v)]), [[true, true], [false, false]]);
	const note = channelForm(empty(), t).find((f) => f.key === "band");
	assert.deepEqual(["121.5", "88.1", "462.5625", "x"].map((v) => note.text(() => v)), ["editor.band.air", "editor.band.bcast", "", ""]);
	// the form's RX Only box follows the RX frequency as it is typed
	const rxOnly = field("rxOnly");
	assert.deepEqual(["121.5", "88.1", "462.5625", "x"].map((v) => rxOnly.implied(() => v)), [true, true, false, false]);
});

test("the channel table shows the mode the radio uses in a receive-only band", () => {
	const mode = columns("channels", empty(), t).find((c) => c.key === "mode");
	assert.deepEqual([[118100000, "fm"], [98500000, "fm"], [146520000, "fm"], [118100000, "dmr"]].map(([rxHz, m]) => mode.format(m, { rxHz, mode: m })),
		["editor.mode.air", "editor.mode.bcast", "FM", "DMR"]);
});

test("Bulk Edit RX Only applies Yes and No to every selected channel without a false error", () => {
	const m = empty();
	m.channels.push(newChannel({ name: "One" }), newChannel({ name: "Two" }), newChannel({ name: "Three" }));
	const c = bulkColumns("channels", m, t).find((x) => x.key === "rxOnly");
	for (const want of [true, false]) {
		let err = null;
		// The same stop-on-error contract as app.js's bulkSet(). A concise setter returning true used to stop at row one.
		for (const r of m.channels) {
			err = c.set(r, want);
			if (err) break;
		}
		assert.equal(err, undefined);
		assert.deepEqual(m.channels.map((r) => r.rxOnly), [want, want, want]);
	}
});

test("Bulk Edit AES selects installed keys of one scheme and clears only AES", () => {
	const m = empty();
	const byAlg = (token) => KEY_ALGS.find((x) => x.token === token);
	m.keyring = ["dmr", "p25", "nxdn"].map((name, n) => ({ alg: byAlg(name).alg, id: n + 1, key: "ce".repeat(32) }));
	const modes = [[0, "dmr"], [2, "p25"], [4, "nxdn"]];
	for (const [n, [kind, mode]] of modes.entries()) {
		const rows = [newChannel({ name: "One", mode: "dmr" }), newChannel({ name: "Two", mode: "dmr" })];
		rows.forEach((r) => { r.kind = kind; });
		const f = bulkColumns("channels", m, t, { rows }).find((c) => c.key === "bulkAes");
		assert.equal(f.label, `editor.keys.alg.${mode}`);
		assert.deepEqual(f.options().map(([k]) => k), [null, n + 1]);
		for (const r of rows) assert.equal(f.set(r, n + 1), undefined);
		for (const r of rows) {
			assert.equal(kind ? r.params.aes : r.dmrPrivacy === DMR_PRIV.aes, true);
			assert.equal(kind ? r.params.keyId : r.dmrPrivacyKey, n + 1);
			f.set(r, null);
			assert.equal(kind ? r.params.aes : r.dmrPrivacy === DMR_PRIV.aes, false);
		}
		if (kind === 2) {
			rows[0].params = { aes: false, des: true, keyId: 17 };
			f.set(rows[0], null);
			assert.deepEqual(rows[0].params, { aes: false, des: true, keyId: 17 });
			f.set(rows[0], n + 1);
			assert.deepEqual(rows[0].params, { aes: true, des: false, keyId: n + 1 });
		}
		if (!kind) {
			rows[0].dmrPrivacy = DMR_PRIV.basic;
			rows[0].dmrPrivacyKey = 23;
			f.set(rows[0], null);
			assert.equal(rows[0].dmrPrivacyKey, 23);
		}
		rows.push(newChannel({ name: "FM" }));
		assert.equal(bulkColumns("channels", m, t, { rows }).some((c) => c.key === "bulkAes"), false);
	}
});

test("Bulk Edit sets no names or numbers, and has nothing to set on zones and RX lists", () => {
	const keys = (table) => bulkColumns(table, empty(), t).map((c) => c.key);
	assert.deepEqual([keys("zones"), keys("rxLists")], [[], []]);
	assert.ok(keys("channels").includes("power"));
	assert.ok(!keys("channels").includes("name") && !keys("contacts").includes("number"));
	assert.ok(keys("contacts").includes("type"));
});

test("the table filter and sort take every column's text, numbers too", () => {
	// a bare Grid: shown() filters and sorts without the DOM
	const m = empty();
	m.contacts.push({ number: 12, name: "Local", id: 9, type: "group", timeslot: 0 }, { number: 3, name: "World", id: 91, type: "group", timeslot: 0 });
	const g = Object.assign(Object.create(Grid.prototype), { columns: columns("contacts", m, t), rows: m.contacts, filter: "", sort: null });
	for (const c of g.columns) for (const r of g.rows) assert.equal(typeof g.text(c, r), "string", c.key);
	g.filter = "12";
	assert.deepEqual(g.shown().map((r) => r.name), ["Local"]);
	g.filter = "";
	g.sort = { key: "number", dir: 1 };
	assert.deepEqual(g.shown().map((r) => r.number), [3, 12]);
});

test("Radio tab ARS server and IP gateway: empty is an absent key, 0 is off", () => {
	const typed = (s) => parseAreaKey(KEYS[0], s, (k, p) => `${k} ${p.min}-${p.max}`);
	for (const s of ["", " ", null]) assert.deepEqual(typed(s), { value: null }, JSON.stringify(s));
	assert.deepEqual(typed("0"), { value: 0 });
	assert.deepEqual(typed(" 3100500 "), { value: 3100500 });
	assert.deepEqual(typed("16776415"), { value: 16776415 });
	for (const s of ["16776416", "-1", "1.5", "abc"]) assert.deepEqual(typed(s), { error: "editor.err.range 0-16776415" }, s);
});

test("an FM channel's signaling ID: its rows show once a type is chosen, the MDC-1200 ID is typed in hex", () => {
	const form = channelForm(empty(), t);
	const f = (key) => form.find((x) => x.key === key);
	const fm = { mode: "fm", aniType: 0 }, mdc = { mode: "fm", aniType: 1 }, dmr = { mode: "dmr", aniType: 1 };
	assert.deepEqual([fm, mdc, dmr].map((r) => f("aniType").show(r)), [true, true, false]);
	assert.deepEqual([fm, mdc, dmr].map((r) => f("aniSend").show(r)), [false, true, false]);
	assert.deepEqual([fm, mdc, dmr].map((r) => f("aniId").show(r)), [false, true, false]);
	assert.deepEqual([fm, mdc, dmr].map((r) => f("aniDecode").show(r)), [false, true, false]);
	assert.equal(f("aniDecode").type, "bool");
	assert.deepEqual(f("aniType").options().map(([v]) => v), [0, 1]);
	assert.deepEqual(f("aniSend").options().map(([v]) => v), [0, 1, 2, 3]);
	const id = f("aniId");
	assert.deepEqual([id.format(0), id.format(0x2B), id.format(0xBEEF)], ["", "002B", "BEEF"]);
	const typed = (s) => {
		const r = { aniId: 0x1234 };
		return id.parse(r, "aniId", s) ?? r.aniId;
	};
	assert.deepEqual(["1a2b", " BEEF ", "0x10", "1", "", "  "].map(typed), [0x1A2B, 0xBEEF, 0x10, 1, 0, 0]);
	for (const s of ["10000", "12G4", "-1", "any"]) assert.equal(typed(s), "editor.err.mdc_id", s);
});
