// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Receive only past a radio's bands (board.toml [hardware] tx_hz, rx_hz, rx_ext_hz, from board.c bands[]): the
// Codeplug Editor makes such a channel RX only, refuses a TX frequency the radio only receives on, warns that RX past
// bands must be on, and writes 700/800/900 MHz and the GHz marker so the radio's own code reads them back (cpsSim).
// Fixtures from site/tests/fixtures.py; run with site/tests/run.sh.

import { test } from "node:test";
import assert from "node:assert/strict";
import { readFileSync, readdirSync, writeFileSync, mkdtempSync, rmSync } from "node:fs";
import { spawnSync } from "node:child_process";
import { join } from "node:path";
import { tmpdir } from "node:os";

import { decode, encode, empty, validate, newChannel, setRadioBands, receiveOnlyBand } from "../static/js/codeplug/model.js";
import { channelForm } from "../static/js/editor/views.js";

const DIR = process.env.RFOUNDRY_SITE_FIXTURES || "build/site-tests";
const fx = JSON.parse(readFileSync(join(DIR, "codeplug.json"), "utf8"));

// the rows of the board whose board.toml [hardware] receives past its bands up to 1120 MHz (tools/boards.py check holds
// them to the board's bands[] table): the test needs one such board, whichever it is
function radioBands() {
	const boards = new URL("../../boards/", import.meta.url);
	for (const id of readdirSync(boards).sort()) {
		let toml;
		try {
			toml = readFileSync(new URL(`${id}/board.toml`, boards), "utf8");
		} catch {
			continue;
		}
		const row = (k) => {
			const m = toml.match(new RegExp(`^${k} = (\\[.*\\])$`, "m"));
			return m ? JSON.parse(m[1]) : null;
		};
		const ext = row("rx_ext_hz");
		if (ext && ext.some(([lo, hi]) => lo <= 700000000 && hi >= 1120000000)) {
			return { tx_hz: row("tx_hz") || [], rx_hz: row("rx_hz") || [], rx_ext_hz: ext };
		}
	}
	throw new Error("no board receives 700-1120 MHz past its bands");
}

const FREQS = [770106250, 851012500, 935500000, 1100000000, 1120000000];

test("the radio's receive-only rows: past the bands, fixed receive rows, transmit bands", () => {
	setRadioBands(radioBands());
	try {
		assert.deepEqual(FREQS.map((hz) => receiveOnlyBand(hz)), ["ext", "ext", "ext", "ext", "ext"]);
		assert.deepEqual([146520000, 446000000, 225000000, 250000000, 120000000, 30000000, 1120000010, 0].map((hz) => receiveOnlyBand(hz)),
			[null, null, null, "rx", "rx", "ext", null, null]);
	} finally {
		setRadioBands(null);
	}
	assert.equal(receiveOnlyBand(851012500), null);	// no radio known: nothing radio-specific
});

test("700/800/900 MHz and past 1 GHz: written and read back by the radio as RX only", () => {
	const m = empty();
	for (const hz of FREQS) m.channels.push(newChannel({ name: `RX ${hz / 1e6}`, rxHz: hz, txHz: hz, rxOnly: true }));
	const img = encode(m);
	const back = decode(img);
	assert.deepEqual(back.channels.map((c) => [c.rxHz, c.txHz, c.rxOnly]), FREQS.map((hz) => [hz, hz, true]));
	const d = mkdtempSync(join(tmpdir(), "rfoundry-rxext-"));
	try {
		const f = join(d, "image.bin");
		writeFileSync(f, img.bytes);
		const r = spawnSync(fx.cpssim, ["--image", f, "--detail"], { encoding: "utf8" });
		assert.equal(r.status, 0, r.stderr);
		for (const hz of FREQS) assert.match(r.stdout, new RegExp(`rx ${hz} tx ${hz} .* rxonly 1 `));
	} finally {
		rmSync(d, { recursive: true, force: true });
	}
});

test("validation: a TX frequency the radio only receives on is an error, RX past the bands a warning", () => {
	const problems = (c) => validate({ ...empty(), channels: [c] }).filter((p) => p.table === "channels" && p.item === c)
		.map((p) => `${p.level}:${p.code}`);
	setRadioBands(radioBands());
	try {
		assert.deepEqual(problems(newChannel({ name: "800", rxHz: 851012500, txHz: 851012500 })), ["error:rx_only_tx", "warning:needs_rx_ext"]);
		assert.deepEqual(problems(newChannel({ name: "800", rxHz: 851012500, txHz: 851012500, rxOnly: true })), ["warning:needs_rx_ext"]);
		// 240-270 MHz receives with RX past bands off: RX only, no warning
		assert.deepEqual(problems(newChannel({ name: "Sat", rxHz: 250000000, txHz: 250000000, rxOnly: true })), []);
		assert.deepEqual(problems(newChannel({ name: "Sat", rxHz: 250000000, txHz: 250000000 })), ["error:rx_only_tx"]);
		// the transmit bands are unchanged, 220-230 MHz included
		for (const hz of [146520000, 446000000, 223500000]) assert.deepEqual(problems(newChannel({ name: "TX", rxHz: hz, txHz: hz })), []);
	} finally {
		setRadioBands(null);
	}
	assert.deepEqual(problems(newChannel({ name: "800", rxHz: 851012500, txHz: 851012500 })), []);
});

test("typing an RX frequency past the bands makes the channel RX only and names it", () => {
	const t = (k) => k;
	setRadioBands(radioBands());
	try {
		const form = channelForm(empty(), t);
		const rx = form.find((f) => f.key === "freqs").fields.find((f) => f.key === "rxHz");
		const typed = (s) => {
			const r = { rxHz: 446006250, txHz: 447006250, rxOnly: false };
			rx.parse(r, "rxHz", s);
			return [r.rxOnly, r.txHz];
		};
		assert.deepEqual(["851.0125", "935.5", "1100", "146.52"].map(typed),
			[[true, 851012500], [true, 935500000], [true, 1100000000], [false, 447006250]]);
		const note = form.find((f) => f.key === "band");
		assert.deepEqual(["770.10625", "250", "146.52"].map((v) => note.text(() => v)), ["editor.band.ext", "editor.band.rx", ""]);
	} finally {
		setRadioBands(null);
	}
});
