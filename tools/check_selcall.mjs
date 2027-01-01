// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// N2UGS five-tone SelCall in the Codeplug Editor (static/js/codeplug/selcall.js, mdctx.js; firmware
// docs/spec/selcall.md): an untouched codeplug round-trips byte for byte, the radio-wide record (settings area key
// 0x7E09) and an FM channel's signaling ID of type 3 are written as the firmware reads them, validation, and undo.
// Run from the repository root:
//
//     node tools/check_selcall.mjs [codeplug.bin]
import fs from "node:fs";
import { CodeplugImage } from "../static/js/codeplug/image.js";
import { decode, encode, empty, newChannel, validate } from "../static/js/codeplug/model.js";
import { decodeArea, getValue } from "../static/js/codeplug/kv.js";
import { channelAddr, CH_SIZE, decodeChannel } from "../static/js/codeplug/records.js";
import { SELCALL_KEY, selcallValue } from "../static/js/codeplug/selcall.js";
import { snapshot, restore } from "../static/js/editor/undo.js";
import { channelForm, columns } from "../static/js/editor/views.js";

let failed = 0;
const check = (name, ok) => {
	console.log((ok ? "ok   " : "FAIL ") + name);
	if (!ok) failed++;
};
const t = (k) => k;

function roundTrip(bytes) {
	const m = decode(CodeplugImage.from(new Uint8Array(bytes)));
	const out = encode(m).bytes.subarray(0, bytes.length);
	let diff = 0;
	for (let i = 0; i < bytes.length; i++) if (bytes[i] !== out[i]) diff++;
	return diff;
}

// 1. Untouched codeplugs round-trip byte for byte: a blank one, and the owner's if given
{
	const blank = empty().base.bytes.slice();
	check("blank codeplug round-trips unchanged", roundTrip(blank) === 0);
	const file = process.argv[2];
	if (file && fs.existsSync(file)) {
		const b = new Uint8Array(fs.readFileSync(file));
		check(`${file} round-trips unchanged`, roundTrip(b) === 0);
	}
}

// 2. The record and channel bits as the firmware reads them (tests/host/ccirTest.c has the same record)
{
	const m = empty();
	m.selcall = { id: "40321", toneMs: 40, leadMs: 2000 };
	const base = { rxHz: 467425000, txHz: 467425000, mode: "fm" };
	const muted = newChannel({ ...base, name: "SEL MUTED", sel5: 2 });
	const open = newChannel({ ...base, name: "SEL OPEN", sel5: 1, sel5Show: false });
	const plain = newChannel({ ...base, name: "PLAIN" });
	m.channels.push(muted, open, plain);
	check("valid settings raise no problem", !validate(m).some((p) => /selcall/.test(p.code)));
	const img = encode(m).bytes;
	const v = getValue(decodeArea(img).entries, SELCALL_KEY);
	check("record bytes", v && [...v].join() === "1,52,48,51,50,49,40,208,7");
	const raw = (i, n) => decodeChannel(i.subarray(channelAddr(n), channelAddr(n) + CH_SIZE), true).dmrId;
	const ids = (i, mm) => mm.channels.map((c) => raw(i, c.number));
	const m2 = decode(CodeplugImage.from(img));
	const by = (mm, n) => mm.channels.find((c) => c.name === n);
	check("muted channel: mark, show, type 3, flag 1", raw(img, by(m2, "SEL MUTED").number) === 0xC30001);
	check("open channel: mark, type 3, no flags", raw(img, by(m2, "SEL OPEN").number) === 0x830000);
	check("plain channel: no signaling", raw(img, by(m2, "PLAIN").number) === 0);
	check("channels read back", by(m2, "SEL MUTED").sel5 === 2 && by(m2, "SEL MUTED").sel5Show && by(m2, "SEL OPEN").sel5 === 1 &&
		!by(m2, "SEL OPEN").sel5Show && by(m2, "PLAIN").sel5 === 0);
	check("no other signaling read", m2.channels.every((c) => !c.mdcTx && !c.dtmfTx && !c.dtmfSelcall && c.dmrId === 0));
	check("record reads back", JSON.stringify(m2.selcall) === JSON.stringify(m.selcall));
	check("re-encoding the read model changes nothing", roundTrip(img.slice()) === 0);
	// Undo brings the radio-wide settings back
	const snap = snapshot(m2);
	m2.selcall = { ...m2.selcall, id: "99999" };
	m2.dtmf = { ...m2.dtmf, ani: "101" };
	restore(m2, snap);
	check("undo restores the SelCall and DTMF settings", m2.selcall.id === "40321" && m2.dtmf.ani === "");
	// Off, and nothing set: the bytes go
	for (const c of m2.channels) c.sel5 = 0;
	m2.selcall = { id: "", toneMs: 100, leadMs: 500 };
	const img3 = encode(m2).bytes;
	check("off: no signaling ID", ids(img3, m2).every((x) => x === 0));
	check("defaults: no record", selcallValue(m2) === null && getValue(decodeArea(img3).entries, SELCALL_KEY) == null);
	// Bits this editor doesn't know stay
	const m4 = decode(CodeplugImage.from(img));
	const c4 = by(m4, "SEL MUTED");
	c4.sel5Raw = 0xC31233;
	c4.sel5 = 1;
	check("unknown flag bits are kept", raw(encode(m4).bytes, c4.number) === 0xC31232);
}

// 3. Validation
{
	const m = empty();
	const c = newChannel({ name: "Two", rxHz: 467425000, txHz: 467425000, mode: "fm", sel5: 1, dtmfTx: 1 });
	m.channels.push(c);
	m.selcall = { id: "123", toneMs: 20, leadMs: 9000 };
	let codes = validate(m).map((p) => p.code);
	for (const k of ["selcall_id", "selcall_tone", "selcall_lead", "selcall_and_other"]) check(`problem ${k}`, codes.includes(k));
	c.dtmfTx = 0;
	m.selcall = { id: "", toneMs: 100, leadMs: 500 };
	const p = validate(m).find((x) => x.code === "selcall_no_id");
	check("a SelCall channel with no ID is a warning", p && p.level === "warning");
}

// 4. The editor shows the fields, and every string they use is there
{
	const m = empty();
	const form = channelForm(m, t);
	const f = (k) => form.find((x) => x.key === k);
	check("channel dialog has the fields", f("sel5") && f("sel5Show"));
	check("Show Other Calls only with SelCall on", !f("sel5Show").show({ mode: "fm", sel5: 0 }) && f("sel5Show").show({ mode: "fm", sel5: 1 }));
	check("channel table has a column", columns("channels", m, t).some((c) => c.key === "sel5"));
	for (const page of ["codeplug", "es/codeplug", "de/codeplug"]) {
		const html = fs.readFileSync(`${page}/index.html`, "utf8");
		const src = ["editor/app.js", "editor/views.js"].map((x) => fs.readFileSync(`static/js/${x}`, "utf8")).join("");
		const keys = new Set([...src.matchAll(/"(editor\.(?:selcall|col\.sel5|form\.selcall|problem\.selcall)[a-z0-9_.]*)"/g)].map((x) => x[1]));
		for (const c of ["id", "tone", "lead", "no_id", "and_other"]) keys.add(`editor.problem.selcall_${c}`);
		for (const n of [0, 1, 2]) keys.add(`editor.selcall.mode${n}`);
		const missing = [...keys].filter((k) => !html.includes(`"${k}":`));
		check(`${page}: ${keys.size} strings present`, missing.length === 0);
		if (missing.length) console.log(missing.join(" "));
	}
}

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
