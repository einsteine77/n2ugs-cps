// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// N2UGS DTMF pages in the Codeplug Editor (static/js/codeplug/firetones.js; firmware docs/spec/dtmf-signaling.md
// section 6): a fire tone department paged by a DTMF code. Untouched codeplugs round-trip byte for byte, a DTMF
// department is written as the firmware reads it (tone A 0xFF00 | digit count, the code a nibble a digit in bytes
// 2 to 5) and reads back, two-tone departments beside it are unchanged, and validation. Also the
// speaker's mode, mute until paged (cp34 firmware): bits 0-1 of the 4th byte of a watching channel's record.
// Run from the repository root:
//
//     node tools/check_dtmfpages.mjs [codeplug.bin]
import fs from "node:fs";
import { CodeplugImage } from "../static/js/codeplug/image.js";
import { decode, encode, empty, newChannel, remove, validate } from "../static/js/codeplug/model.js";
import { FIRE_AREA, FIRE_PER_CHANNEL, crc32, fireDtmfOk, newFireTone } from "../static/js/codeplug/firetones.js";

let failed = 0;
const check = (name, ok) => {
	console.log((ok ? "ok   " : "FAIL ") + name);
	if (!ok) failed++;
};
const HEADER = 16;

function diffCount(a, b) {
	let diff = 0;
	for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) diff++;
	return diff;
}
function roundTrip(bytes) {
	const m = decode(CodeplugImage.from(new Uint8Array(bytes)));
	return diffCount(bytes, encode(m).bytes.subarray(0, bytes.length));
}
const area = (bytes) => bytes.subarray(FIRE_AREA[0], FIRE_AREA[1]);
const reload = (m) => decode(CodeplugImage.from(encode(m).bytes.slice()));

// 1. Untouched codeplugs round-trip byte for byte: a blank one, and the owner's if given
{
	check("blank codeplug round-trips unchanged", roundTrip(empty().base.bytes.slice()) === 0);
	const file = process.argv[2];
	if (file && fs.existsSync(file)) {
		const b = new Uint8Array(fs.readFileSync(file));
		check(`${file} round-trips unchanged`, roundTrip(b) === 0);
		const m = decode(CodeplugImage.from(b.slice()));
		check(`${file}: no department reads as a DTMF page`, m.fireTones.every((d) => d.dtmf === ""));
	}
}

// 2. Code checks
{
	for (const ok of ["123", "1234", "A*#D9", "0123456#", "ABCD"]) check(`"${ok}" is a valid code`, fireDtmfOk(ok));
	for (const bad of ["", "12", "123456789", "12E4", "12 34", "abc", null]) check(`"${bad}" is not a valid code`, !fireDtmfOk(bad));
}

// 3. A DTMF department beside two-tone ones: bytes as the firmware reads them, and back
{
	const m = empty();
	const ch = newChannel({ name: "FIRE DISP", rxHz: 154430000, txHz: 154430000, mode: "fm" });
	const dmr = newChannel({ name: "DMR", rxHz: 441000000, txHz: 446000000, mode: "dmr" });
	m.channels.push(ch, dmr);
	const eng = newFireTone("ENGINE 1");
	const st4 = { ...newFireTone("STATION 4"), dtmf: "1234" };
	const odd = { ...newFireTone("STATION 9"), dtmf: "A*#D9" };
	m.fireTones.push(eng, st4, odd);
	ch.fire = [eng, st4, odd];
	dmr.fire = [st4];
	check("valid departments raise no fire problem", !validate(m).some((p) => /fire/.test(p.code)));
	const bytes = encode(m).bytes;
	const a = area(bytes);
	const ent = (i) => [...a.subarray(HEADER + 16 * i, HEADER + 16 * i + 6)];
	check("ENGINE 1 is a tone entry (3490, 6009, 10, 30)", JSON.stringify(ent(0)) === JSON.stringify([0xA2, 0x0D, 0x79, 0x17, 10, 30]));
	check("STATION 4 is 04 FF 21 43 00 00", JSON.stringify(ent(1)) === JSON.stringify([4, 0xFF, 0x21, 0x43, 0, 0]));
	check("STATION 9 is 05 FF EA DF 09 00", JSON.stringify(ent(2)) === JSON.stringify([5, 0xFF, 0xEA, 0xDF, 0x09, 0]));
	check("names follow the code", String.fromCharCode(...a.subarray(HEADER + 16 + 6, HEADER + 16 + 15)) === "STATION 4");
	const watch = HEADER + 16 * 3;
	check("one channel watches (the DMR one is skipped)", a[6] === 1 && a[7] === 0);
	check("the FM channel watches all three", a[watch + 2] === 3 && [...a.subarray(watch + 4, watch + 7)].join() === "0,1,2");
	const back = reload(m);
	check("codes read back", back.fireTones.map((d) => d.dtmf).join("|") === "|1234|A*#D9");
	check("ENGINE 1's tones read back", back.fireTones[0].a === 349 && Math.abs(back.fireTones[0].b - 600.9) < 1e-9);
	check("a DTMF department reads back without tones", back.fireTones[1].a === 0 && back.fireTones[1].b === 0);
	check("the channel's list reads back", back.channels.find((c) => c.name === "FIRE DISP").fire.length === 3);
	check("re-encoding the read-back codeplug changes nothing", diffCount(bytes, encode(back).bytes) === 0);

	// a lower-case code is written upper case
	const lc = empty();
	const d = { ...newFireTone("LOWER"), dtmf: "ab1" };
	lc.fireTones.push(d);
	check("a lower-case code is written upper case", reload(lc).fireTones[0].dtmf === "AB1");
}

// 4. Validation
{
	const m = empty();
	const ch = newChannel({ name: "FIRE", rxHz: 154430000, txHz: 154430000, mode: "fm" });
	m.channels.push(ch);
	const short = { ...newFireTone("SHORT"), dtmf: "12" };
	const bad = { ...newFireTone("BAD"), dtmf: "12E4" };
	const one = { ...newFireTone("ONE"), dtmf: "555" };
	const two = { ...newFireTone("TWO"), dtmf: "555" };
	m.fireTones.push(short, bad, one, two);
	const probs = validate(m);
	const on = (d, code) => probs.some((p) => p.item === d && p.code === code);
	check("too short a code is an error", on(short, "fire_dtmf") && probs.find((p) => p.item === short).level === "error");
	check("a code with E is an error", on(bad, "fire_dtmf"));
	check("the same code twice is a warning", on(two, "fire_dtmf_dup") && probs.find((p) => p.item === two && p.code === "fire_dtmf_dup").level === "warning");
	check("a DTMF department's tones aren't checked", !probs.some((p) => [short, bad, one, two].includes(p.item) && /fire_hz|fire_len/.test(p.code)));

	// the per-channel cap covers two-tone and DTMF departments together
	const cap = empty();
	const c = newChannel({ name: "CAP", rxHz: 154430000, txHz: 154430000, mode: "fm" });
	cap.channels.push(c);
	for (let i = 0; i <= FIRE_PER_CHANNEL; i++) {
		const t = newFireTone(`D${i}`);
		if (i % 2) t.dtmf = String(100 + i);
		cap.fireTones.push(t);
	}
	c.fire = [...cap.fireTones];
	check(`${FIRE_PER_CHANNEL + 1} departments on a channel, mixed, is an error`, validate(cap).some((p) => p.code === "fire_channel_many"));
	c.fire = cap.fireTones.slice(0, FIRE_PER_CHANNEL);
	check(`${FIRE_PER_CHANNEL} mixed is fine`, !validate(cap).some((p) => p.code === "fire_channel_many"));
}

// 5. Untouched when unused: a codeplug with two-tone departments only is the same with this editor as before
{
	const m = empty();
	const ch = newChannel({ name: "FIRE", rxHz: 154430000, txHz: 154430000, mode: "fm" });
	m.channels.push(ch);
	const eng = newFireTone("ENGINE 1");
	m.fireTones.push(eng);
	ch.fire = [eng];
	const bytes = encode(m).bytes.slice();
	check("a two-tone-only codeplug round-trips unchanged", roundTrip(bytes) === 0);
	const blank = empty().base.bytes.slice();
	check("no departments: the area stays blank", area(encode(empty()).bytes).every((x, i) => x === area(blank)[i]));
}

// 6. The speaker's mode (Mute until paged): bits 0-1 of the record's 4th byte
{
	check("a new channel's speaker is always on", newChannel().fireMute === 0);
	const m = empty();
	const fm = (name) => newChannel({ name, rxHz: 154430000, txHz: 154430000, mode: "fm" });
	const muted = fm("MUTED"), open = fm("OPEN"), idle = fm("IDLE");
	m.channels.push(muted, open, idle);
	const eng = newFireTone("ENGINE 1"), pg = { ...newFireTone("STATION 4"), dtmf: "1234" };
	m.fireTones.push(eng, pg);
	muted.fire = [eng, pg];
	open.fire = [pg];
	const off = encode(m).bytes.slice();
	const at = HEADER + 16 * 2;		// MUTED's record (4 + 2 bytes), then OPEN's (4 + 1)
	const of = (x, name) => x.channels.find((c) => c.name === name);
	const read = (bytes) => decode(CodeplugImage.from(bytes.slice()));
	check("mode 0: both records' 4th byte is 0", area(off)[at + 3] === 0 && area(off)[at + 9] === 0);
	check("mode 0 round-trips unchanged and reads 0", roundTrip(off) === 0 && of(read(off), "MUTED").fireMute === 0);
	for (const mode of [1, 2]) {
		muted.fireMute = mode;
		const on = encode(m).bytes.slice();
		check(`mode ${mode}: only that channel's 4th byte is ${mode}`, area(on)[at + 3] === mode && area(on)[at + 9] === 0);
		check(`mode ${mode}: only the flags and the CRC change`, [...on.keys()].filter((i) => on[i] !== off[i])
			.map((i) => i - FIRE_AREA[0]).every((i) => i === at + 3 || (i >= 8 && i < 12)));
		const back = read(on);
		check(`mode ${mode} reads back, the other channels 0`, of(back, "MUTED").fireMute === mode && of(back, "OPEN").fireMute === 0 && of(back, "IDLE").fireMute === 0);
		check(`mode ${mode} round-trips unchanged`, roundTrip(on) === 0);
		of(back, "MUTED").fireMute = 0;
		check(`mode ${mode} back to 0 gives the codeplug from before`, diffCount(off, encode(back).bytes) === 0);
	}
	// a flags byte as another writer could leave it: 3 reads as 2, bits 2-7 aren't kept
	const raw = (flags) => {
		const b = off.slice(), a = area(b);
		a[at + 3] = flags;
		const len = new DataView(a.buffer, a.byteOffset).getUint32(12, true);
		new DataView(a.buffer, a.byteOffset).setUint32(8, crc32(a.subarray(HEADER, HEADER + len)), true);
		return b;
	};
	for (const [flags, mode] of [[3, 2], [0xFC, 0], [0xFD, 1], [0xFF, 2]]) {
		const back = read(raw(flags));
		check(`flags ${flags} read as mode ${mode} and are written ${mode}`, of(back, "MUTED").fireMute === mode && area(encode(back).bytes)[at + 3] === mode);
	}
	check("a codeplug without departments reads 0", reload((() => { const b = empty(); b.channels.push(fm("A")); return b; })()).channels.every((c) => c.fireMute === 0));

	const none = (c) => validate(m).filter((p) => p.code === "fire_mute_none" && p.item === c);
	check("with departments: no warning", none(muted).length === 0);
	remove(m, "fireTones", [eng]);
	check("one of two departments deleted: no warning", none(muted).length === 0);
	remove(m, "fireTones", [pg]);
	for (const [mode, n] of [[0, 0], [1, 1], [2, 1]]) {
		muted.fireMute = mode;
		check(`no department left, mode ${mode}: ${n ? "a" : "no"} warning`, none(muted).length === n && none(muted).every((p) => p.level === "warning"));
	}
	muted.mode = "dmr";
	check("no warning on a DMR channel", none(muted).length === 0);
	muted.mode = "fm";
	muted.kind = 1;
	check("no warning on a channel of a system's kind", none(muted).length === 0);
}

console.log(failed ? `${failed} FAILED` : "all passed");
process.exit(failed ? 1 : 0);
