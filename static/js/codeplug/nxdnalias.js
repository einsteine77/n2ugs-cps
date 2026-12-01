// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 23): the NXDN alias the radio sends with its calls, in the format Kenwood radios show as
// the caller's name. Kept in the settings area:
//   0x8026 the alias's characters, printable ASCII, at most 14, no terminator; absent: no alias sent
// In the model: general.nxdnAlias, a string, or null when absent

import { decodeArea, getValue, setValue, deleteValue, dedupe, putArea } from "./kv.js?v=1d6c7e0b1c";

export const KEY_NXDN_ALIAS = 0x8026;
export const NXDN_ALIAS_MAX = 14;

// What the radio can send: printable ASCII only
export const aliasOk = (s) => s.length <= NXDN_ALIAS_MAX && /^[\x20-\x7E]*$/.test(s);

export function decodeNxdnAlias(m, b) {
	const v = getValue(decodeArea(b).entries, KEY_NXDN_ALIAS);
	let s = null;
	if (v && v.length) {
		s = "";
		for (const x of v.subarray(0, NXDN_ALIAS_MAX)) s += x >= 0x20 && x <= 0x7E ? String.fromCharCode(x) : " ";
	}
	m.general = { ...m.general, nxdnAlias: s };
}

export function encodeNxdnAlias(m, b) {
	const area = decodeArea(b);
	if (area.state === "newer") return;
	const s = (m.general?.nxdnAlias ?? "").slice(0, NXDN_ALIAS_MAX);
	const want = s && aliasOk(s) ? Uint8Array.from(s, (ch) => ch.charCodeAt(0)) : null;
	const have = getValue(area.entries, KEY_NXDN_ALIAS);
	if ((have == null && want == null) || (have && want && have.length === want.length && have.every((x, j) => x === want[j]))) return;
	const entries = dedupe(area.entries);
	putArea(b, want == null ? deleteValue(entries, KEY_NXDN_ALIAS) : setValue(entries, KEY_NXDN_ALIAS, want));
}
