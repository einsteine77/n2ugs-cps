// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// DTMF signaling (N2UGS firmware, docs/spec/dtmf-signaling.md): the radio's ANI sent as DTMF PTT ID, and the codes the
// radio listens for (selective call, remote stun, kill and revive). One record in the codeplug settings area, key
// 0x7E06:
//   u8 1 (version); ANI, selcall, stun, kill, revive: 16 bytes each, the digits then NULs; u8 tone ms; u8 gap ms;
//   u16 little endian clear token (0 none: a new nonzero value clears a remote stun or kill once)
// Per channel an FM channel's signaling ID of type 2 (mdctx.js): dtmfTx, dtmfDecode, dtmfSelcall.
// In the model: m.dtmf = { ani, selcall, stun, kill, revive, toneMs, gapMs, token }.

import { decodeArea, getValue, setValue, deleteValue, dedupe, putArea } from "./kv.js?v=a246801c71";

export const DTMF_KEY = 0x7E06;
export const DTMF_DIGITS = 16;
export const DTMF_MS_MIN = 40, DTMF_MS_MAX = 255, DTMF_MS_DEFAULT = 80;
const STR = ["ani", "selcall", "stun", "kill", "revive"];
const LEN = 1 + STR.length * DTMF_DIGITS + 4;
const DIGIT = /^[0-9A-D*#]*$/;

export const dtmfDigitsOk = (s) => typeof s === "string" && s.length <= DTMF_DIGITS && DIGIT.test(s);
export const normDigits = (s) => String(s ?? "").toUpperCase().replace(/\s+/g, "");

export function emptyDtmf() {
	return { ani: "", selcall: "", stun: "", kill: "", revive: "", toneMs: DTMF_MS_DEFAULT, gapMs: DTMF_MS_DEFAULT, token: 0 };
}

// The model's record as the area holds it; absent: the defaults (written back as absent while nothing is set)
export function decodeDtmfSig(m, bytes) {
	m.dtmf = emptyDtmf();
	const v = getValue(decodeArea(bytes).entries, DTMF_KEY);
	if (!v || v.length < 1 + STR.length * DTMF_DIGITS || v[0] !== 1) return;
	STR.forEach((k, i) => {
		const at = 1 + i * DTMF_DIGITS;
		let s = "";
		for (let j = 0; j < DTMF_DIGITS && v[at + j]; j++) s += String.fromCharCode(v[at + j]);
		m.dtmf[k] = normDigits(s).replace(/[^0-9A-D*#]/g, "");
	});
	const t0 = 1 + STR.length * DTMF_DIGITS;
	if (v.length >= t0 + 2) {
		m.dtmf.toneMs = v[t0] >= DTMF_MS_MIN ? v[t0] : DTMF_MS_DEFAULT;
		m.dtmf.gapMs = v[t0 + 1] >= DTMF_MS_MIN ? v[t0 + 1] : DTMF_MS_DEFAULT;
	}
	if (v.length >= t0 + 4) m.dtmf.token = v[t0 + 2] | (v[t0 + 3] << 8);
}

// Nothing set (no digits, the default timing, no clear token): no record
const isEmpty = (d) => !d || (STR.every((k) => !d[k]) && (d.toneMs ?? DTMF_MS_DEFAULT) === DTMF_MS_DEFAULT &&
	(d.gapMs ?? DTMF_MS_DEFAULT) === DTMF_MS_DEFAULT && !d.token);

export function dtmfSigValue(m) {
	const d = m.dtmf;
	if (isEmpty(d)) return null;
	const out = new Uint8Array(LEN);
	out[0] = 1;
	STR.forEach((k, i) => {
		const s = normDigits(d[k]).replace(/[^0-9A-D*#]/g, "").slice(0, DTMF_DIGITS);
		for (let j = 0; j < s.length; j++) out[1 + i * DTMF_DIGITS + j] = s.charCodeAt(j);
	});
	const t0 = 1 + STR.length * DTMF_DIGITS;
	const ms = (v) => (Number.isInteger(v) && v >= DTMF_MS_MIN && v <= DTMF_MS_MAX ? v : DTMF_MS_DEFAULT);
	out[t0] = ms(d.toneMs);
	out[t0 + 1] = ms(d.gapMs);
	out[t0 + 2] = (d.token ?? 0) & 0xFF;
	out[t0 + 3] = ((d.token ?? 0) >> 8) & 0xFF;
	return out;
}

// Written only when it differs from what the area holds, so an untouched codeplug keeps its area byte for byte
export function encodeDtmfSig(m, bytes) {
	const area = decodeArea(bytes);
	if (area.state === "newer") return;
	const want = dtmfSigValue(m), have = getValue(area.entries, DTMF_KEY);
	if (want ? have && have.length === want.length && have.every((x, i) => x === want[i]) : !have) return;
	let entries = dedupe(area.entries);
	entries = want ? setValue(entries, DTMF_KEY, want) : deleteValue(entries, DTMF_KEY);
	putArea(bytes, entries);
}

// A new clear token: the radio drops a remote stun or kill the first time it reads it (never 0 or the one held)
export function newClearToken(old) {
	let t = 0;
	while (!t || t === old) t = 1 + Math.floor(Math.random() * 0xFFFF);
	return t;
}

export function validateDtmfSig(m, err, warn) {
	const d = m.dtmf;
	if (!d) return;
	const item = { name: "DTMF" };
	for (const k of STR) if (!dtmfDigitsOk(d[k] ?? "")) err("general", item, `dtmf_${k}`, "dtmf_digits");
	for (const k of ["toneMs", "gapMs"]) {
		const v = d[k];
		if (!Number.isInteger(v) || v < DTMF_MS_MIN || v > DTMF_MS_MAX) err("general", item, `dtmf_${k}`, "dtmf_ms");
	}
	const codes = ["selcall", "stun", "kill", "revive"].map((k) => d[k]).filter(Boolean);
	if (new Set(codes).size !== codes.length) err("general", item, "dtmf_codes", "dtmf_same_code");
	if (d.ani && codes.includes(d.ani)) warn("general", item, "dtmf_ani", "dtmf_ani_code");
	const uses = m.channels.filter((c) => c.mode === "fm" && !c.kind);
	if (!d.ani && uses.some((c) => c.dtmfTx)) warn("general", item, "dtmf_ani", "dtmf_no_ani");
	if (!d.selcall && uses.some((c) => c.dtmfSelcall)) warn("general", item, "dtmf_selcall", "dtmf_no_selcall");
	for (const c of uses) {
		if ((c.dtmfTx || c.dtmfDecode || c.dtmfSelcall) && (c.mdcTx || c.mdcDecode))
			err("channels", c, "dtmfTx", "dtmf_and_mdc");
	}
}
