// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The CTCSS tail (records.js ctcssTail): byte 0x32 with our mark, as the firmware reads it (codeplug.c). What another
// program left there is no tail and stays. Then the dialog's field, and the CSV. Run from the repository root:
//
//     node tools/check_ctcsstail.mjs
class El {
	constructor(tag) { this.tag = tag; this.childNodes = []; this.attrs = {}; this.on = {}; this.className = ""; this.hidden = false; this.style = {}; this.dataset = {}; this.value = ""; this._t = ""; }
	append(...k) { for (const x of k.flat()) if (x != null && x !== false) this.childNodes.push(x instanceof El ? x : Object.assign(new El("#text"), { _t: String(x) })); }
	appendChild(x) { this.append(x); return x; }
	replaceChildren(...k) { this.childNodes = []; this.append(...k); }
	setAttribute(k, v) { this.attrs[k] = v; if (["id", "value", "type"].includes(k)) this[k] = v; if (k === "class") this.className = v; }
	addEventListener(k, f) { this.on[k] = f; }
	showModal() {}
	close() { this.closed = true; }
	get textContent() { return this._t + this.childNodes.map((c) => c.textContent).join(""); }
	set textContent(v) { this.childNodes = []; this._t = String(v); }
	find(f) { for (const c of this.childNodes) { if (f(c)) return c; const r = c.find(f); if (r) return r; } return null; }
}
globalThis.Node = globalThis.Element = globalThis.HTMLElement = El;
globalThis.document = { body: new El("body"), createElement: (t) => new El(t), createElementNS: (_, t) => new El(t), createTextNode: (s) => Object.assign(new El("#text"), { _t: String(s) }), documentElement: { lang: "en" }, getElementById: () => null, querySelector: () => null, addEventListener() {} };
globalThis.window ??= globalThis;

const { channelForm, formDialog } = await import("../static/js/editor/views.js");
const { decode, empty, encode, newChannel } = await import("../static/js/codeplug/model.js");
const { setKind } = await import("../static/js/codeplug/channelmodes.js");

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${got}`));
	if (!ok) failed++;
};
const { decodeChannel, encodeChannel } = await import("../static/js/codeplug/records.js");
const { exportTable, importTable } = await import("../static/js/codeplug/csv.js");
const t = (k) => k;
const m = empty();
const make = (f = {}) => newChannel({ name: "FM", rxHz: 146940000, txHz: 146340000, txTone: "100.0", ...f });

// The record's byte: what the firmware's test (codeplugEditTest.c) has
const r = encodeChannel(make(), new Uint8Array(56).fill(0xFF), true);
check("off by default, nothing written", r[0x32] === 0 && decodeChannel(r, true).ctcssTail === 0, r[0x32]);
for (const [value, byte] of [[1, 0x55], [2, 0x95], [3, 0xD5]]) {
	encodeChannel(make({ ctcssTail: value }), r, true);
	check(`tail ${value} is 0x${byte.toString(16)}`, r[0x32] === byte && decodeChannel(r, true).ctcssTail === value, r[0x32]);
}
encodeChannel(make(), r, true);
check("off again clears it", r[0x32] === 0, r[0x32]);
for (const byte of [0xC0, 0x40, 0x20, 0xFF, 0xE0, 0x35]) {
	r[0x32] = byte;
	const c = decodeChannel(r, true);
	encodeChannel(c, r, true);
	check(`0x${byte.toString(16)} from another program: no tail, kept`, c.ctcssTail === 0 && r[0x32] === byte, r[0x32]);
}

// Through a whole codeplug image
m.channels = [{ ...make({ ctcssTail: 1 }), number: 1 }, { ...make({ name: "B" }), number: 2 }];
const back = decode(encode(m));
const chs = (back.model ?? back).channels;
check("an image keeps each channel's own", chs[0].ctcssTail === 1 && chs[1].ctcssTail === 0, chs.map((c) => c.ctcssTail));

// The dialog
function open(ch) {
	let saved = null;
	formDialog("", channelForm(m, t, { record: ch }), ch, t, (work) => (saved = work));
	const dlg = document.body.childNodes.at(-1);
	const by = (key) => dlg.find((e) => e.id === "f-" + key);
	const sync = () => dlg.find((e) => e.className === "form-grid").on.change();
	return {
		shown: () => !dlg.find((e) => e.childNodes.some((c) => c.id === "f-ctcssTail")).hidden,
		tone(v) { by("txTone").value = v; sync(); },
		pick(v) { const s = by("ctcssTail"); s.selectedIndex = s._opts.findIndex(([x]) => x === v); sync(); },
		save() {
			const b = dlg.find((e) => e.tag === "button" && e.textContent === "editor.save_record");
			(b.on.click ?? b.onclick)();
			return saved;
		},
	};
}
let d = open(make());
check("shown with a CTCSS tone", d.shown());
d.pick(2);
check("the choice is saved", d.save()?.ctcssTail === 2);
d = open(make());
d.tone("D023N");
check("hidden with DCS", !d.shown());
d.tone("");
check("hidden with no tone", !d.shown());
d.tone("88.5");
check("shown again with a tone typed", d.shown());
check("hidden on a DMR channel", !open(make({ mode: "dmr" })).shown());

// CSV
const csv = exportTable(m, "channels");
check("the CSV has the column", /CTCSS Tail/.test(csv) && /,180,/.test(csv), csv.slice(0, 300));
importTable(m, csv.replace(/,180,/, ",55 Hz,"));
check("and it is read back", m.channels[0].ctcssTail === 3 && m.channels[1].ctcssTail === 0, m.channels.map((c) => c.ctcssTail));
process.exit(failed ? 1 : 0);
