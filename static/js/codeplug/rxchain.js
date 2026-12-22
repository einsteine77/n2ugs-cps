// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// RX group lists of more than 32 talkgroups (N2UGS firmware, docs/spec/open-firmware-cps.md 7.3.6.1). A list record
// holds 32 contacts and the 76 records fill their area, so a longer list continues in other list slots. Settings
// area key 0x7E08 holds one byte per list: byte n - 1 is the slot list n continues in (1-76), 0 none. A list is its
// first slot and up to 3 continuation slots (128 contacts); a continuation slot carries the list's name again and no
// channel names it. qdmr and other firmware read the slots as separate lists.
// In the model a list is one entry, its first slot's number; l.cont keeps the continuation slots it had, so a list
// that didn't change is written back byte for byte.

import { decodeArea, getValue, setValue, deleteValue, dedupe, putArea } from "./kv.js?v=a246801c71";

export const LIST_NEXT_KEY = 0x7E08;
export const LIST_RECORD = 32;	// contacts in one slot
export const LIST_CHAIN = 4;	// slots in one list, the first included
export const LIST_SLOTS = 76;

// The links as the area holds them: 76 bytes, 0 where none (absent or a newer area: none)
export function readLinks(bytes) {
	const out = new Uint8Array(LIST_SLOTS);
	const area = decodeArea(bytes);
	if (area.state === "newer") return out;
	const v = getValue(area.entries, LIST_NEXT_KEY);
	if (v) out.set(v.subarray ? v.subarray(0, LIST_SLOTS) : v.slice(0, LIST_SLOTS));
	return out;
}

// The slots of the list that starts in slot first, as the radio walks them: a link to an unused slot, back to a slot
// already walked or past the fourth slot ends it. used(n): slot n is in use
export function chainOf(links, used, first) {
	const out = [first];
	let s = first;
	while (out.length < LIST_CHAIN) {
		const next = links[s - 1];
		if (!next || next > LIST_SLOTS || out.includes(next) || !used(next)) break;
		out.push(next);
		s = next;
	}
	return out;
}

// The slots that start a list: every used slot no list's chain continues into. A loop of continuation slots with no
// first slot (a damaged area) is read as lists of their own, so nothing is lost
export function listStarts(links, used) {
	const inChain = new Set();
	for (let n = 1; n <= LIST_SLOTS; n++) {
		if (!used(n)) continue;
		const next = links[n - 1];
		if (next && next !== n && next <= LIST_SLOTS && used(next)) inChain.add(next);
	}
	const starts = [];
	for (let n = 1; n <= LIST_SLOTS; n++) if (used(n) && !inChain.has(n)) starts.push(n);
	// slots in a loop nobody starts: each one a list of its own
	const reached = new Set();
	for (const s of starts) for (const x of chainOf(links, used, s)) reached.add(x);
	for (let n = 1; n <= LIST_SLOTS; n++) if (used(n) && !reached.has(n)) starts.push(n);
	return starts.sort((a, b) => a - b);
}

// Slots a list of this many contacts takes
export const slotsFor = (count) => Math.max(1, Math.ceil(count / LIST_RECORD));

// Where each list goes: its own number first, then continuation slots, the ones it had if they're still free, else
// the lowest free ones. lists: [{ number, ids, cont }]. Returns Map(first slot -> [slots]) and the slots wanted beyond
// the 76 (0 when everything fits)
export function placeLists(lists) {
	const taken = new Set(lists.map((l) => l.number));
	const plan = new Map();
	let short = 0;
	const free = () => {
		for (let n = 1; n <= LIST_SLOTS; n++) if (!taken.has(n)) return n;
		return 0;
	};
	for (const l of lists) {
		const slots = [l.number];
		const need = Math.min(slotsFor(l.ids.length), LIST_CHAIN) - 1;
		for (const s of l.cont ?? []) {
			if (slots.length > need) break;
			if (s >= 1 && s <= LIST_SLOTS && !taken.has(s)) {
				taken.add(s);
				slots.push(s);
			}
		}
		while (slots.length <= need) {
			const s = free();
			if (!s) {
				short += need + 1 - slots.length;
				break;
			}
			taken.add(s);
			slots.push(s);
		}
		plan.set(l.number, slots);
	}
	return { plan, short };
}

// The links for a plan, written to the area only when they changed; none at all: no key
export function writeLinks(bytes, plan) {
	const links = new Uint8Array(LIST_SLOTS);
	for (const slots of plan.values()) for (let i = 0; i + 1 < slots.length; i++) links[slots[i] - 1] = slots[i + 1];
	let len = LIST_SLOTS;
	while (len > 0 && !links[len - 1]) len--;
	const area = decodeArea(bytes);
	if (area.state === "newer") return;
	const have = getValue(area.entries, LIST_NEXT_KEY);
	const want = len ? links.slice(0, len) : null;
	if (want ? have && have.length === want.length && want.every((x, i) => x === have[i]) : !have) return;
	let entries = dedupe(area.entries);
	entries = want ? setValue(entries, LIST_NEXT_KEY, want) : deleteValue(entries, LIST_NEXT_KEY);
	putArea(bytes, entries);
}
