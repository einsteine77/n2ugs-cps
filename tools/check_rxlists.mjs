// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// N2UGS RX group lists of more than 32 talkgroups in the Codeplug Editor (static/js/codeplug/rxchain.js, model.js;
// firmware docs/spec/open-firmware-cps.md 7.3.6.1): an untouched codeplug round-trips byte for byte, a long list is
// written as its first slot plus continuation slots linked by settings area key 0x7E08 and read back as one list,
// each slot stays an ordinary record other software can read, and validation. Run from the repository root:
//
//     node tools/check_rxlists.mjs [codeplug.bin]
import fs from "node:fs";
import { CodeplugImage } from "../static/js/codeplug/image.js";
import { decode, encode, empty, newContact, validate } from "../static/js/codeplug/model.js";
import { decodeArea, getValue } from "../static/js/codeplug/kv.js";
import { LIST_COUNTS, LISTS, LIST_SIZE, decodeList, LIMITS } from "../static/js/codeplug/records.js";
import { LIST_NEXT_KEY } from "../static/js/codeplug/rxchain.js";

let failed = 0;
const check = (name, ok) => {
	console.log((ok ? "ok   " : "FAIL ") + name);
	if (!ok) failed++;
};

function roundTrip(bytes) {
	const m = decode(CodeplugImage.from(new Uint8Array(bytes)));
	const out = encode(m).bytes.subarray(0, bytes.length);
	let diff = 0;
	for (let i = 0; i < bytes.length; i++) if (bytes[i] !== out[i]) diff++;
	return diff;
}

const count = (b, n) => b[LIST_COUNTS + n - 1];
const slot = (b, n) => decodeList(b.subarray(LISTS + (n - 1) * LIST_SIZE, LISTS + n * LIST_SIZE), count(b, n));
const links = (b) => getValue(decodeArea(b).entries, LIST_NEXT_KEY);

// A model with n group contacts, TG 1001.. (contacts 1..n)
function withContacts(n) {
	const m = empty();
	for (let i = 1; i <= n; i++) m.contacts.push(newContact({ name: `TG ${1000 + i}`, id: 1000 + i, type: "group" }));
	return m;
}

// 1. Untouched codeplugs round-trip byte for byte: a blank one, and the owner's if given
{
	check("blank codeplug round-trips unchanged", roundTrip(empty().base.bytes.slice()) === 0);
	const file = process.argv[2];
	if (file && fs.existsSync(file)) {
		const b = new Uint8Array(fs.readFileSync(file));
		check(`${file} round-trips unchanged`, roundTrip(b) === 0);
		check(`${file} has no list links`, !links(b));
	}
}

// 2. A list of 32 or fewer: one slot, no key (as before)
{
	const m = withContacts(40);
	m.rxLists.push({ number: null, name: "Short", contacts: m.contacts.slice(0, 32) });
	const b = encode(m).bytes;
	check("32 contacts: one slot of 32", count(b, 1) === 33 && slot(b, 1).contacts.length === 32);
	check("32 contacts: no continuation slot, no key", count(b, 2) === 0 && !links(b));
}

// 3. A list of 100: slot 1 and three continuation slots, linked, read back as one list
let long;
{
	const m = withContacts(140);
	m.rxLists.push({ number: null, name: "Long", contacts: m.contacts.slice(0, 100) });
	const b = encode(m).bytes;
	long = b.slice();
	check("100 contacts: slots 1-4 of 32, 32, 32 and 4", [1, 2, 3, 4].map((n) => count(b, n) - 1).join() === "32,32,32,4");
	check("100 contacts: every slot carries the list's name", [1, 2, 3, 4].every((n) => slot(b, n).name === "Long"));
	check("100 contacts: the slots hold 1-32, 33-64, 65-96, 97-100 (qdmr reads them as lists)",
		slot(b, 2).contacts[0] === 33 && slot(b, 3).contacts[31] === 96 && slot(b, 4).contacts.join() === "97,98,99,100");
	const l = links(b);
	check("100 contacts: key 0x7E08 links 1 -> 2 -> 3 -> 4", l && l.length === 3 && l[0] === 2 && l[1] === 3 && l[2] === 4);
	const back = decode(CodeplugImage.from(b.slice()));
	check("read back: one list, not four", back.rxLists.length === 1 && back.rxLists[0].number === 1);
	check("read back: its 100 contacts in order", back.rxLists[0].contacts.length === 100 &&
		back.rxLists[0].contacts.every((c, i) => c.number === i + 1));
	check("read back: written again unchanged", roundTrip(b.slice()) === 0);
	check("128 is the most a list holds", LIMITS.rxListContacts === 128);
}

// 4. Shortened back to 20: the continuation slots freed, the key removed
{
	const m = decode(CodeplugImage.from(long.slice()));
	m.rxLists[0].contacts = m.rxLists[0].contacts.slice(0, 20);
	const b = encode(m).bytes;
	check("shortened to 20: one slot", count(b, 1) === 21 && count(b, 2) === 0 && count(b, 3) === 0 && count(b, 4) === 0);
	check("shortened to 20: key removed", !links(b));
}

// 5. A new list in the middle keeps the long list's slots where it can, and takes free ones
{
	const m = decode(CodeplugImage.from(long.slice()));
	m.rxLists.push({ number: null, name: "Other", contacts: m.contacts.slice(100, 110) });
	const b = encode(m).bytes;
	const back = decode(CodeplugImage.from(b.slice()));
	const lng = back.rxLists.find((l) => l.name === "Long"), oth = back.rxLists.find((l) => l.name === "Other");
	check("a second list: both read back whole", back.rxLists.length === 2 && lng.contacts.length === 100 && oth.contacts.length === 10);
	check("a second list: the long one kept its slots 2-4", lng.cont && lng.cont.join() === "2,3,4" && oth.number === 5);
}

// 6. Validation: more than 128 in a list, more slots than the 76
{
	const m = withContacts(200);
	m.rxLists.push({ number: null, name: "Too long", contacts: m.contacts.slice(0, 129) });
	check("129 contacts: too_many", validate(m).some((p) => p.table === "rxLists" && p.code === "too_many"));
	const m2 = withContacts(128);
	for (let i = 0; i < 20; i++) m2.rxLists.push({ number: null, name: `L${i}`, contacts: m2.contacts.slice(0, 128) });
	const p = validate(m2).find((x) => x.code === "rx_list_slots");
	check("20 lists of 128 (80 slots): rx_list_slots", p && p.params.count === 80 && p.params.max === 76);
	const m3 = withContacts(128);
	for (let i = 0; i < 19; i++) m3.rxLists.push({ number: null, name: `L${i}`, contacts: m3.contacts.slice(0, 128) });
	check("19 lists of 128 (76 slots): fits", !validate(m3).some((x) => x.code === "rx_list_slots"));
}

// 7. A link the radio ignores (to an unused slot) reads as no link
{
	const b = long.slice();
	b[LIST_COUNTS + 2 - 1] = 0;	// slot 2 unused: the list ends after slot 1, slots 3 and 4 are lists of their own
	const back = decode(CodeplugImage.from(b));
	check("a link to an unused slot ends the list there", back.rxLists.find((l) => l.number === 1).contacts.length === 32);
}

console.log(failed ? `${failed} FAILED` : "all passed");
process.exit(failed ? 1 : 0);
