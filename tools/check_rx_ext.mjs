// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Receive-only channels past the radio's bands in the Codeplug Editor (N2UGS firmware: board.c rx_ext, 16–65,
// 174–400 and 480–1120 MHz with Tools > RX past bands On; open-firmware-cps.md 7.3.3 for the GHz field): the
// frequency field round-trips at 700/800/900 MHz and above 1 GHz, such a channel is RX only with TX on RX, a TX
// frequency there can't be saved, the transmit bands stay as they were, and untouched codeplugs stay byte for byte.
// Run from the repository root:
//
//     node tools/check_rx_ext.mjs [codeplug.bin] [records.hex]
//
// records.hex, when named, receives the test channels' 56-byte records (one hex line each) for the firmware's own
// decoder (codeplug_openfw_decode) to read back.
import fs from "node:fs";
import { CodeplugImage } from "../static/js/codeplug/image.js";
import { decode, encode, empty, newChannel, validate, listenBand, needsRxExt } from "../static/js/codeplug/model.js";
import { channelAddr, CH_SIZE, decodeChannel } from "../static/js/codeplug/records.js";
import { getFreq, putFreq, parseFreq, mhz, CHANNEL_MAX_HZ } from "../static/js/codeplug/fields.js";
import { channelForm } from "../static/js/editor/views.js";

let failed = 0;
const check = (name, ok) => {
	console.log((ok ? "ok   " : "FAIL ") + name);
	if (!ok) failed++;
};
const t = (k) => k;
const hex = (b) => [...b].map((x) => x.toString(16).padStart(2, "0")).join(" ");

function roundTrip(bytes) {
	const m = decode(CodeplugImage.from(new Uint8Array(bytes)));
	const out = encode(m).bytes.subarray(0, bytes.length);
	let diff = 0;
	for (let i = 0; i < bytes.length; i++) if (bytes[i] !== out[i]) diff++;
	return diff;
}

// 1. The field: plain BCD below 1 GHz, the 0xA/0xB marker above (the spec's own example: 1120 MHz = 00 00 00 B2)
{
	const b = new Uint8Array(4);
	const field = (hz) => (putFreq(b, 0, hz), hex(b));
	check("770.10625 MHz = 25 06 01 77", field(770106250) === "25 06 01 77");
	check("851.0125 MHz = 50 12 10 85", field(851012500) === "50 12 10 85");
	check("935.5 MHz = 00 00 55 93", field(935500000) === "00 00 55 93");
	check("1000.0 MHz = 00 00 00 a0", field(1000000000) === "00 00 00 a0");
	check("1100.0 MHz = 00 00 00 b0", field(1100000000) === "00 00 00 b0");
	check("1120.0 MHz = 00 00 00 b2 (spec 7.3.3)", field(1120000000) === "00 00 00 b2");
	for (const hz of [770106250, 851012500, 935500000, 999999990, 1000000000, 1055123450, 1100000000, 1120000000]) {
		putFreq(b, 0, hz);
		check(`${mhz(hz)} MHz reads back in a channel record`, getFreq(b, 0, true) === hz);
	}
	putFreq(b, 0, 1100000000);
	check("a GHz field outside a channel record stays malformed", getFreq(b, 0) === null);
	check("438.5 MHz unchanged = 00 00 85 43", field(438500000) === "00 00 85 43" && getFreq(b, 0, true) === 438500000);
	b.set([0, 0, 0, 0xC0]);
	check("top nibble 0xC is no frequency", getFreq(b, 0, true) === null);
}

// 2. Typing a frequency
{
	check("851.0125 parses", parseFreq("851.0125") === 851012500);
	check("1100 parses for a channel", parseFreq("1100", CHANNEL_MAX_HZ) === 1100000000);
	check("1120 parses for a channel, 1120.00001 doesn't", parseFreq("1120", CHANNEL_MAX_HZ) === 1120000000 &&
		parseFreq("1120.00001", CHANNEL_MAX_HZ) === null);
	check("other fields stay below 1 GHz", parseFreq("1100") === null && parseFreq("999.99999") === 999999990);
	check("bands: 851 ext, 146.52 none, 222.5 none (TX band), 255.55 ext, 50 ext, 70 low FM",
		listenBand(851012500) === "ext" && listenBand(146520000) === null && listenBand(222500000) === null &&
		listenBand(255550000) === "ext" && listenBand(50000000) === "ext" && listenBand(70000000) === "low_fm");
	check("band edges: 174/400/480 MHz transmit, 174.0125/399.99/480.0125 receive only",
		listenBand(174000000) === null && listenBand(400000000) === null && listenBand(480000000) === null &&
		listenBand(174012500) === "ext" && listenBand(399990000) === "ext" && listenBand(480012500) === "ext");
	check("240–270 MHz needs no RX past bands", !needsRxExt(255550000) && needsRxExt(851012500));
}

// 3. The channel dialog: an RX frequency past the bands makes the channel RX only, TX on RX
{
	const m = empty();
	const form = channelForm(m, t);
	const pair = form.find((f) => f.key === "freqs");
	const rx = pair.fields.find((f) => f.key === "rxHz"), tx = pair.fields.find((f) => f.key === "txHz");
	const c = newChannel({ name: "Test", rxHz: 446006250, txHz: 446006250 });
	check("typing 851.0125 MHz takes", rx.parse(c, "rxHz", "851.0125") === undefined);
	check("... and makes the channel RX only with TX on RX", c.rxOnly === true && c.txHz === 851012500);
	const value = (k) => (k === "rxHz" ? "851.0125" : "");
	check("... the TX box is locked", pair.disabled(c, value) === true);
	const note = form.find((f) => f.key === "band");
	check("... and the band note says so", note.text(value) === "editor.band.ext");
	const g = newChannel({ name: "GHz" });
	check("typing 1100 MHz takes", rx.parse(g, "rxHz", "1100") === undefined && g.rxHz === 1100000000 && g.rxOnly);
	check("typing 1120.5 MHz is refused", rx.parse(g, "rxHz", "1120.5") === "editor.err.bad_freq");
	const ham = newChannel({ name: "2m" });
	check("146.52 MHz stays a transmit channel", rx.parse(ham, "rxHz", "146.52") === undefined && !ham.rxOnly);
	check("the TX box takes 146.52", tx.parse(ham, "txHz", "146.52") === undefined && ham.txHz === 146520000);
}

// 4. Validation: no TX past the bands, one note for the radio's switch
{
	const m = empty();
	const ext = (name, hz, rxOnly = true, txHz = hz) => newChannel({ name, rxHz: hz, txHz, rxOnly });
	m.channels.push(ext("700 RX", 770106250), ext("800 RX", 851012500, true), ext("900 RX", 935500000),
		ext("GHz RX", 1100000000), ext("Sat RX", 255550000), newChannel({ name: "2m", rxHz: 146520000, txHz: 146520000 }));
	let p = validate(m);
	check("RX-only channels past the bands: no error", !p.some((x) => x.level === "error"));
	const note = p.find((x) => x.code === "rx_ext_on");
	check("one RX past bands note, 4 channels (240–270 not counted)", p.filter((x) => x.code === "rx_ext_on").length === 1 && note.params.n === 4);
	m.channels[1].rxOnly = false;
	p = validate(m);
	check("RX past the bands without RX Only: an error", p.some((x) => x.level === "error" && x.code === "listen_tx_ext" && x.item === m.channels[1]));
	m.channels[1].rxOnly = true;
	m.channels[5].txHz = 851012500;
	p = validate(m);
	check("TX past the bands on a 2 m channel: an error", p.some((x) => x.level === "error" && x.code === "listen_tx_ext" && x.item === m.channels[5]));
	m.channels[5].txHz = 146520000;
	m.channels[5].rxHz = 1120000010;
	check("1120.00001 MHz: bad frequency", validate(m).some((x) => x.code === "bad_freq"));
	m.channels[5].rxHz = 146520000;
	m.channels.push(newChannel({ name: "222", rxHz: 223500000, txHz: 223500000 }), newChannel({ name: "UHF", rxHz: 446000000, txHz: 446000000 }));
	check("222.5 and 446 MHz stay transmit channels", !validate(m).some((x) => x.level === "error"));
	m.channels.push(newChannel({ name: "No ext", rxHz: 146520000, txHz: 146520000 }));
	const plain = empty();
	plain.channels.push(newChannel({ name: "2m", rxHz: 146520000, txHz: 146520000 }));
	check("no channel past the bands: no note", !validate(plain).some((x) => x.code === "rx_ext_on"));
}

// 5. Encode, read back, and hand the records to the firmware's decoder
{
	const m = empty();
	const want = [["700 RX", 770106250, "fm"], ["800 RX", 851012500, "fm"], ["800 DMR", 851012500, "dmr"],
		["900 RX", 935500000, "fm"], ["GHz RX", 1100000000, "fm"], ["Top RX", 1120000000, "fm"]];
	for (const [name, hz, mode] of want) m.channels.push(newChannel({ name, rxHz: hz, txHz: hz, mode, rxOnly: true }));
	const img = encode(m).bytes;
	const m2 = decode(CodeplugImage.from(img));
	const lines = [];
	for (const [name, hz] of want) {
		const c = m2.channels.find((x) => x.name === name);
		check(`${name} reads back at ${mhz(hz)} MHz, RX only`, c && c.rxHz === hz && c.txHz === hz && c.rxOnly);
		const r = img.subarray(channelAddr(c.number), channelAddr(c.number) + CH_SIZE);
		check(`${name} record decodes`, decodeChannel(r, true)?.rxHz === hz);
		lines.push(`${hz} ${[...r].map((x) => x.toString(16).padStart(2, "0")).join("")}`);
	}
	check("re-encoding the read model changes nothing", roundTrip(img.slice()) === 0);
	if (process.argv[3]) fs.writeFileSync(process.argv[3], lines.join("\n") + "\n");
}

// 6. Untouched codeplugs round-trip byte for byte: a blank one, and the owner's if given
{
	check("blank codeplug round-trips unchanged", roundTrip(empty().base.bytes.slice()) === 0);
	// the owner's: once read and written, byte for byte; a first pass may move settings keys inside the settings area
	// (0xE000, the W2WFP keys' new numbers, tools/check_keys_move.mjs) and nowhere else
	const file = process.argv[2];
	if (file && fs.existsSync(file)) {
		const b = new Uint8Array(fs.readFileSync(file));
		const once = encode(decode(CodeplugImage.from(b))).bytes.subarray(0, b.length);
		let outside = 0;
		for (let i = 0; i < b.length; i++) if (b[i] !== once[i] && (i < 0xE000 || i >= 0xF000)) outside++;
		check(`${file}: nothing changes outside the settings area`, outside === 0);
		check(`${file} round-trips unchanged once written`, roundTrip(once.slice()) === 0);
	}
}

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
