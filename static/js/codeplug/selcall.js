// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Five-tone SelCall, CCIR tones (N2UGS firmware, docs/spec/selcall.md). One record in the codeplug settings area, key
// 0x7E09: u8 1 (version); the radio's own ID, 5 ASCII digits or NULs for none; u8 tone ms; u16 little endian lead-in ms.
// Per channel an FM channel's signaling ID of type 3 (mdctx.js): sel5 (0 off, 1 on, 2 on with the speaker shut until the
// radio is called) and sel5Show (show the calls heard for other radios).
// In the model: m.selcall = { id, toneMs, leadMs }.

import { decodeArea, getValue, setValue, deleteValue, dedupe, putArea } from "./kv.js";

export const SELCALL_KEY = 0x7E09;
export const SELCALL_TONES = [40, 70, 100];
export const SELCALL_TONE_MIN = 40, SELCALL_TONE_MAX = 100, SELCALL_TONE_DEFAULT = 100;
export const SELCALL_LEAD_MAX = 4000, SELCALL_LEAD_DEFAULT = 500;
const LEN = 9;

export const selcallIdOk = (s) => s === "" || /^[0-9]{5}$/.test(s);
export const emptySelcall = () => ({ id: "", toneMs: SELCALL_TONE_DEFAULT, leadMs: SELCALL_LEAD_DEFAULT });

const toneOk = (v) => Number.isInteger(v) && v >= SELCALL_TONE_MIN && v <= SELCALL_TONE_MAX;
const leadOk = (v) => Number.isInteger(v) && v >= 0 && v <= SELCALL_LEAD_MAX;

export function decodeSelcall(m, bytes) {
	m.selcall = emptySelcall();
	const v = getValue(decodeArea(bytes).entries, SELCALL_KEY);
	if (!v || v.length < LEN || v[0] !== 1) return;
	const id = String.fromCharCode(...v.subarray(1, 6)).replace(/\0+$/, "");
	if (selcallIdOk(id)) m.selcall.id = id;
	if (toneOk(v[6])) m.selcall.toneMs = v[6];
	const lead = v[7] | (v[8] << 8);
	if (leadOk(lead)) m.selcall.leadMs = lead;
}

// Everything at its default: no record
export function selcallValue(m) {
	const s = { ...emptySelcall(), ...m.selcall };
	const id = selcallIdOk(s.id) ? s.id : "", tone = toneOk(s.toneMs) ? s.toneMs : SELCALL_TONE_DEFAULT;
	const lead = leadOk(s.leadMs) ? s.leadMs : SELCALL_LEAD_DEFAULT;
	if (!id && tone === SELCALL_TONE_DEFAULT && lead === SELCALL_LEAD_DEFAULT) return null;
	const out = new Uint8Array(LEN);
	out[0] = 1;
	for (let i = 0; i < id.length; i++) out[1 + i] = id.charCodeAt(i);
	out[6] = tone;
	out[7] = lead & 0xFF;
	out[8] = lead >> 8;
	return out;
}

// Written only when the settings changed since the area was read, so an untouched codeplug keeps it byte for byte
export function encodeSelcall(m, bytes) {
	const area = decodeArea(bytes);
	if (area.state === "newer") return;
	const read = {};
	decodeSelcall(read, bytes);
	const now = { ...emptySelcall(), ...m.selcall };
	if (Object.keys(now).every((k) => now[k] === read.selcall[k])) return;
	const want = selcallValue(m);
	const entries = dedupe(area.entries);
	putArea(bytes, want ? setValue(entries, SELCALL_KEY, want) : deleteValue(entries, SELCALL_KEY));
}

export function validateSelcall(m, err, warn) {
	const s = m.selcall;
	const uses = m.channels.filter((c) => c.mode === "fm" && !c.kind && c.sel5);
	if (s) {
		const item = { name: "SelCall" };
		if (!selcallIdOk(s.id ?? "")) err("general", item, "selcall_id", "selcall_id");
		if (!toneOk(s.toneMs)) err("general", item, "selcall_toneMs", "selcall_tone");
		if (!leadOk(s.leadMs)) err("general", item, "selcall_leadMs", "selcall_lead");
		if (!s.id && uses.length) warn("general", item, "selcall_id", "selcall_no_id");
	}
	for (const c of uses) {
		if (c.mdcTx || c.mdcDecode || c.dtmfTx || c.dtmfDecode || c.dtmfSelcall) err("channels", c, "sel5", "selcall_and_other");
	}
}
