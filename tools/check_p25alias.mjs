// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The channel editor's Talker alias on a P25 channel, through the dialog itself (static/js/editor/views.js formDialog):
// it shares the record's bits with DMR's Talker Alias TS1, whose hidden list must not undo it on save. A minimal DOM
// stands in for the browser. Run from the repository root:
//
//     node tools/check_p25alias.mjs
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
const t = (k) => k;
const m = empty();

// The channel's dialog: tick(on), pick(key, value), shown(key), save() the channel as saved
function open(ch) {
	let saved = null;
	formDialog("", channelForm(m, t, { record: ch }), ch, t, (work) => (saved = work));
	const dlg = document.body.childNodes.at(-1);
	const by = (key) => dlg.find((e) => e.id === "f-" + key);
	const row = (key) => dlg.find((e) => e.childNodes.some((c) => c.id === "f-" + key));
	const body = dlg.find((e) => e.className === "form-grid");
	const sync = () => body.on.change();
	return {
		ticked: () => by("p25Alias").checked,
		shown: (key) => !row(key).hidden,
		tick(on) { by("p25Alias").checked = on; sync(); },
		pick(key, v) { const s = by(key); s.selectedIndex = s._opts.findIndex(([x]) => x === v); sync(); },
		save() {
			const b = dlg.find((e) => e.tag === "button" && e.textContent === "editor.save_record");
			(b.on.click ?? b.onclick)();
			return saved;
		},
	};
}
const p25 = (alias = 0) => {
	const c = newChannel({ name: "P25", rxHz: 433000000, txHz: 433000000, aliasTs1: alias });
	setKind(m, c, 2);
	return c;
};

let d = open(p25());
check("off on a new channel, and shown", !d.ticked() && d.shown("p25Alias") && !d.shown("aliasTs1"));
d.tick(true);
let c = d.save();
check("ticked and saved: on", c?.aliasTs1 === 2, c?.aliasTs1);
m.channels = [c];
c = decode(encode(m)).channels[0];
check("... in the codeplug too", c.kind === 2 && c.aliasTs1 === 2, c.aliasTs1);
d = open(c);
check("... and ticked when opened again", d.ticked());
check("saved untouched: still on", d.save().aliasTs1 === 2);
d = open(c);
d.tick(false);
check("unticked and saved: off", d.save().aliasTs1 === 0);

// The APRS bit of the same field is kept either way
d = open(p25(1));
d.tick(true);
check("on beside the APRS bit", d.save().aliasTs1 === 3);
d = open(p25(3));
d.tick(false);
check("off, the APRS bit kept", d.save().aliasTs1 === 1);

// An FM channel made P25 and ticked in one go
d = open(newChannel({ name: "FM", rxHz: 433000000, txHz: 433000000, mode: "fm" }));
check("not shown on an FM channel", !d.shown("p25Alias"));
d.pick("mode", "k2");
d.tick(true);
c = d.save();
check("FM made P25 and ticked in one go", c.kind === 2 && c.aliasTs1 === 2, c.aliasTs1);

// DMR keeps its own list
const dmr = newChannel({ name: "DMR", rxHz: 433000000, txHz: 433000000, mode: "dmr", aliasTs1: 2 });
d = open(dmr);
check("DMR shows its list, not the box", d.shown("aliasTs1") && !d.shown("p25Alias"));
check("DMR saved untouched keeps its alias", d.save().aliasTs1 === 2);
d = open(dmr);
d.pick("aliasTs1", 3);
check("DMR's list still sets it", d.save().aliasTs1 === 3);
// what the box shows is what is saved, also after the mode was changed in the dialog
d = open(dmr);
d.pick("mode", "k2");
const shown = d.ticked();
c = d.save();
check("DMR made P25: saved as the box shows", c.kind === 2 && ((c.aliasTs1 & 2) !== 0) === shown, `${shown} ${c.aliasTs1}`);

console.log(failed ? `${failed} FAILED` : "all passed");
process.exit(failed ? 1 : 0);
