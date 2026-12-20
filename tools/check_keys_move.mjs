// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The W2WFP settings keys' move from 0x8001-0x8037 to 0x7D01-0x7D37 (static/js/codeplug/kv.js moveOldKeys, moveArea;
// firmware docs/spec/w2wfp.md 1): a codeplug with only the old numbers reads under the new ones and saves only those,
// one with only the new numbers is unchanged, and where both are present the new number's value wins. Run from the
// repository root:
//
//     node tools/check_keys_move.mjs
import { decode, encode, empty } from "../static/js/codeplug/model.js";
import { CodeplugImage } from "../static/js/codeplug/image.js";
import { decodeArea, encodeArea, getValue, KV_ADDR, KV_SIZE, W2_OLD_FIRST, W2_OLD_LAST } from "../static/js/codeplug/kv.js";

let failed = 0;
const check = (name, ok) => {
	console.log((ok ? "ok   " : "FAIL ") + name);
	if (!ok) failed++;
};

// A blank codeplug whose settings area holds entries, as stored
function withArea(entries) {
	const b = empty().base.bytes.slice();
	b.set(encodeArea(entries), KV_ADDR);
	return b;
}
const e = (key, ...v) => ({ key, value: Uint8Array.from(v) });
// The area's keys as stored (old numbers included): decodeArea moves them, so read the raw entries
function storedKeys(bytes) {
	const s = bytes.subarray(KV_ADDR, KV_ADDR + KV_SIZE), hdr = s[5], len = s[6] | (s[7] << 8), out = [];
	for (let o = hdr; o < hdr + len;) {
		out.push(s[o] | (s[o + 1] << 8));
		o += 4 + (s[o + 2] | (s[o + 3] << 8));
	}
	return out;
}
const hasOld = (keys) => keys.some((k) => k >= W2_OLD_FIRST && k <= W2_OLD_LAST);

// 1. Old numbers only: read under the new ones; a save stores only the new
{
	const b = withArea([e(0x0001, 1, 2, 3, 0), e(0x8001, 0xE8, 0x03), e(0x8029, 2), e(0x8026, 0x4E, 0x32)]);
	const a = decodeArea(b);
	check("old only: delay read at 0x7D01", getValue(a.entries, 0x7D01)?.[1] === 0x03);
	check("old only: style read at 0x7D29", getValue(a.entries, 0x7D29)?.[0] === 2);
	check("old only: alias read at 0x7D26", getValue(a.entries, 0x7D26)?.length === 2);
	check("old only: no old number read", getValue(a.entries, 0x8001) === null);
	const m = decode(CodeplugImage.from(b));
	check("old only: the model has the style", m.general.displayStyle === 2 && m.general.pttDelay === 1000);
	const out = encode(m).bytes;
	const keys = storedKeys(out);
	check("old only: a save stores no old number", !hasOld(keys));
	check("old only: a save keeps every value", getValue(decodeArea(out).entries, 0x7D01)?.[0] === 0xE8 &&
		getValue(decodeArea(out).entries, 0x0001)?.[2] === 3 && keys.includes(0x7D26));
}

// 2. New numbers only: unchanged, byte for byte
{
	const b = withArea([e(0x7D01, 0x10, 0x00), e(0x7D29, 1)]);
	const out = encode(decode(CodeplugImage.from(b))).bytes;
	let diff = 0;
	for (let i = KV_ADDR; i < KV_ADDR + KV_SIZE; i++) if (out[i] !== b[i]) diff++;
	check("new only: the area round-trips unchanged", diff === 0);
}

// 3. Both: the new number's value wins, the old entry goes
{
	const b = withArea([e(0x8029, 1), e(0x7D29, 3), e(0x8011, 40)]);
	const a = decodeArea(b);
	check("both: the new value read", getValue(a.entries, 0x7D29)?.[0] === 3);
	check("both: an old key without a new one moves", getValue(a.entries, 0x7D11)?.[0] === 40);
	check("both: one entry a key", a.entries.length === 2);
	const keys = storedKeys(encode(decode(CodeplugImage.from(b))).bytes);
	check("both: a save stores no old number", !hasOld(keys) && keys.filter((k) => k === 0x7D29).length === 1);
}

console.log(failed ? `check_keys_move: ${failed} failed` : "check_keys_move: all passed");
process.exit(failed ? 1 : 0);
