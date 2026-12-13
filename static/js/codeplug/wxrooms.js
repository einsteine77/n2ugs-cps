// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// WIRES-X favorite rooms (N2UGS firmware, core/ui/ui_wiresx.c; docs/spec/ysf.md 9.3): the rooms the radio's WIRES-X
// screen lists, to connect without typing an ID. One record in the codeplug settings area, key 0x7E05:
//   u8 1 (version), u8 n (up to 16), then per room: u24 room ID (little endian, 1-99999), u8 name length (0-16),
//   the name (Latin-1, no terminator)
// In the model: m.wxRooms = [{ room, name }].

import { decodeArea, getValue, setValue, deleteValue, dedupe, putArea } from "./kv.js?v=4217a3fb1e";

export const WX_ROOMS_KEY = 0x7E05;
export const WX_ROOM_MAX = 16;
export const WX_ROOM_NAME = 16;
export const WX_ID_MAX = 99999;

const latin1 = (s) => Array.from(String(s), (ch) => { const c = ch.charCodeAt(0); return c >= 0x20 && c < 0x7F ? c : 0x3F; });

export function newWxRoom(list) {
	return { room: null, name: `ROOM ${list.length + 1}` };
}

export function decodeWxRooms(m, bytes) {
	m.wxRooms = [];
	const v = getValue(decodeArea(bytes).entries, WX_ROOMS_KEY);
	if (!v || v.length < 2 || v[0] !== 1) return;
	let at = 2;
	for (let i = 0; i < v[1] && at + 4 <= v.length; i++) {
		const room = v[at] | (v[at + 1] << 8) | (v[at + 2] << 16), len = v[at + 3];
		if (len > WX_ROOM_NAME || at + 4 + len > v.length) return;
		m.wxRooms.push({ room, name: String.fromCharCode(...v.subarray(at + 4, at + 4 + len)) });
		at += 4 + len;
	}
}

// The rooms that go to the radio: a valid ID only (a bad row is a problem, not written)
const usable = (r) => r && Number.isInteger(r.room) && r.room >= 1 && r.room <= WX_ID_MAX;

export function wxRoomsValue(m) {
	const list = (m.wxRooms || []).filter(usable).slice(0, WX_ROOM_MAX);
	if (!list.length) return null;
	const out = [1, list.length];
	for (const r of list) {
		const name = latin1(String(r.name ?? "").trim()).slice(0, WX_ROOM_NAME);
		out.push(r.room & 0xFF, (r.room >> 8) & 0xFF, (r.room >> 16) & 0xFF, name.length, ...name);
	}
	return Uint8Array.from(out);
}

// Written only when it differs from what the area holds, so an untouched codeplug keeps its area byte for byte
export function encodeWxRooms(m, bytes) {
	const area = decodeArea(bytes);
	if (area.state === "newer") return;
	const want = wxRoomsValue(m), have = getValue(area.entries, WX_ROOMS_KEY);
	if (want ? have && have.length === want.length && have.every((x, i) => x === want[i]) : !have) return;
	let entries = dedupe(area.entries);
	entries = want ? setValue(entries, WX_ROOMS_KEY, want) : deleteValue(entries, WX_ROOMS_KEY);
	putArea(bytes, entries);
}

export function validateWxRooms(m, err, warn) {
	const rooms = m.wxRooms || [];
	const seen = new Set();
	for (const r of rooms) {
		if (!usable(r)) err("wxRooms", r, "room", "wx_room_id", { max: WX_ID_MAX });
		else if (seen.has(r.room)) warn("wxRooms", r, "room", "wx_room_dup");
		if (usable(r)) seen.add(r.room);
	}
	if (rooms.length > WX_ROOM_MAX) err("wxRooms", null, null, "wx_rooms_too_many", { max: WX_ROOM_MAX });
}
