// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// N2UGS DTMF signaling in the Codeplug Editor (static/js/codeplug/dtmfsig.js, mdctx.js; firmware
// docs/spec/dtmf-signaling.md): an untouched codeplug round-trips byte for byte, the radio-wide record (settings area
// key 0x7E06) and an FM channel's signaling ID of type 2 are written as the firmware reads them, and validation.
// Run from the repository root:
//
//     node tools/check_dtmf.mjs [codeplug.bin]
import fs from "node:fs";
import { CodeplugImage } from "../static/js/codeplug/image.js";
import { decode, encode, empty, newChannel, validate } from "../static/js/codeplug/model.js";
import { decodeArea, getValue } from "../static/js/codeplug/kv.js";
import { channelAddr, CH_SIZE, decodeChannel } from "../static/js/codeplug/records.js";
import { DTMF_KEY, dtmfSigValue, newClearToken } from "../static/js/codeplug/dtmfsig.js";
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

// 2. The record and channel bits as the firmware reads them
{
	const m = empty();
	m.dtmf = { ani: "12a#", selcall: "2468", stun: "*99#", kill: "*98#", revive: "*97#", toneMs: 100, gapMs: 60, token: 0x1234 };
	m.dtmf.ani = "12A#";
	const fm = newChannel({ name: "FM PTTID", rxHz: 146520000, txHz: 146520000, mode: "fm", dtmfTx: 3, dtmfDecode: true, dtmfSelcall: true });
	const plain = newChannel({ name: "FM plain", rxHz: 146550000, txHz: 146550000, mode: "fm" });
	m.channels.push(fm, plain);
	check("valid DTMF settings raise no DTMF problem", !validate(m).some((p) => /dtmf/.test(p.code)));
	const img = encode(m).bytes;
	const v = getValue(decodeArea(img).entries, DTMF_KEY);
	check("record is key 0x7E06, version 1, 85 bytes", v && v.length === 85 && v[0] === 1);
	const str = (at) => String.fromCharCode(...v.subarray(at, at + 16)).replace(/\0+$/, "");
	check("record strings at 1/17/33/49/65", str(1) === "12A#" && str(17) === "2468" && str(33) === "*99#" && str(49) === "*98#" && str(65) === "*97#");
	check("record padding is NUL", v[5] === 0 && v[16] === 0);
	check("record timing and token", v[81] === 100 && v[82] === 60 && v[83] === 0x34 && v[84] === 0x12);
	const n = m.channels.indexOf(fm) + 1, num = fm.number ?? n;
	const r = img.subarray(channelAddr(num), channelAddr(num) + CH_SIZE);
	const raw = decodeChannel(r, true).dmrId;
	check("channel signaling ID: mark, opts BOT|EOT|decode, type 2", ((raw >>> 16) & 0xFF) === (0x80 | (7 << 4) | 2));
	check("channel flags: selective call bit", (raw & 0xFFFF) === 1);
	const m2 = decode(CodeplugImage.from(img));
	const c2 = m2.channels.find((c) => c.name === "FM PTTID"), p2 = m2.channels.find((c) => c.name === "FM plain");
	check("channel fields read back", c2.dtmfTx === 3 && c2.dtmfDecode && c2.dtmfSelcall && c2.mdcTx === 0 && c2.dmrId === 0);
	check("plain channel stays plain", p2.dtmfTx === 0 && !p2.dtmfDecode && !p2.dtmfSelcall);
	check("record reads back", JSON.stringify(m2.dtmf) === JSON.stringify(m.dtmf));
	check("re-encoding the read model changes nothing", roundTrip(img.slice()) === 0);
	// Only EOT, no selcall
	c2.dtmfTx = 2; c2.dtmfDecode = false; c2.dtmfSelcall = false;
	const img3 = encode(m2).bytes;
	const r3 = img3.subarray(channelAddr(c2.number), channelAddr(c2.number) + CH_SIZE);
	const raw3 = decodeChannel(r3, true).dmrId;
	check("EOT only: opts 2, no flags", ((raw3 >>> 16) & 0xFF) === (0x80 | (2 << 4) | 2) && (raw3 & 0xFFFF) === 0);
	// All off: the channel's ID bytes are a DMR ID 0 again
	c2.dtmfTx = 0;
	const m4 = decode(CodeplugImage.from(encode(m2).bytes));
	const c4 = m4.channels.find((c) => c.name === "FM PTTID");
	check("all off: no signaling ID", c4.dtmfTx === 0 && c4.dmrId === 0 && !c4.dtmfSelcall);
	// Nothing set: no record
	m4.dtmf = { ani: "", selcall: "", stun: "", kill: "", revive: "", toneMs: 80, gapMs: 80, token: 0 };
	check("nothing set: no record", dtmfSigValue(m4) === null && getValue(decodeArea(encode(m4).bytes).entries, DTMF_KEY) == null);
}

// 3. Validation
{
	const m = empty();
	m.dtmf = { ani: "12E", selcall: "11", stun: "11", kill: "", revive: "", toneMs: 20, gapMs: 80, token: 0 };
	const both = newChannel({ name: "Both", rxHz: 146520000, txHz: 146520000, mode: "fm", dtmfTx: 1, mdcTx: 1 });
	m.channels.push(both);
	const codes = validate(m).map((p) => p.code);
	check("bad digits", codes.includes("dtmf_digits"));
	check("bad timing", codes.includes("dtmf_ms"));
	check("same code twice", codes.includes("dtmf_same_code"));
	check("MDC and DTMF on one channel", codes.includes("dtmf_and_mdc"));
	m.dtmf = { ani: "", selcall: "", stun: "", kill: "", revive: "", toneMs: 80, gapMs: 80, token: 0 };
	both.mdcTx = 0;
	both.dtmfSelcall = true;
	const c2 = validate(m).map((p) => p.code);
	check("no ANI with PTT ID / no selcall code", c2.includes("dtmf_no_ani") && c2.includes("dtmf_no_selcall"));
	const tok = newClearToken(5);
	check("clear token nonzero and new", tok > 0 && tok <= 0xFFFF && tok !== 5);
}

// 4. The editor shows the fields
{
	const m = empty();
	const keys = channelForm(m, t).map((f) => f.key);
	check("channel dialog has DTMF fields", ["dtmfTx", "dtmfDecode", "dtmfSelcall"].every((k) => keys.includes(k)));
	check("channel table has a DTMF column", columns("channels", m, t).some((c) => c.key === "dtmfTx"));
}

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
