// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The channel editor's fire tone picker (static/js/editor/views.js): a DTMF page shows its code, a two-tone or
// long-tone department its tones in Hz, and the search finds a department by its DTMF code; and its Speaker
// list (mute until paged). A minimal DOM stands in
// for the browser. Run from the repository root:
//
//     node tools/check_firepicker.mjs
class El {
	constructor(tag) { this.tag = tag; this.childNodes = []; this.attrs = {}; this.on = {}; this.className = ""; this.hidden = false; this.style = {}; this.dataset = {};
		this.classList = { toggle() {}, add() {}, remove() {}, contains: () => false }; this._t = ""; }
	append(...k) { for (const x of k.flat()) if (x != null && x !== false) this.childNodes.push(x instanceof El ? x : Object.assign(new El("#text"), { _t: String(x) })); }
	appendChild(x) { this.append(x); return x; }
	replaceChildren(...k) { this.childNodes = []; this.append(...k); }
	setAttribute(k, v) { this.attrs[k] = v; if (k === "class") this.className = v; }
	addEventListener(k, f) { this.on[k] = f; }
	get textContent() { return this._t + this.childNodes.map((c) => c.textContent).join(""); }
	set textContent(v) { this.childNodes = []; this._t = String(v); }
	all(cls) { return this.childNodes.flatMap((c) => [...(String(c.className).split(" ").includes(cls) ? [c] : []), ...c.all(cls)]); }
}
globalThis.Node = globalThis.Element = globalThis.HTMLElement = El;
globalThis.document = { body: new El("body"), createElement: (t) => new El(t), createElementNS: (_, t) => new El(t), createTextNode: (s) => Object.assign(new El("#text"), { _t: String(s) }), documentElement: { lang: "en" }, getElementById: () => null, querySelector: () => null, addEventListener() {} };
globalThis.window ??= globalThis;

const { channelForm } = await import("../static/js/editor/views.js");
const { empty, newChannel } = await import("../static/js/codeplug/model.js");
const { newFireTone } = await import("../static/js/codeplug/firetones.js");

let failed = 0;
const check = (name, ok, got) => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${got}`));
	if (!ok) failed++;
};
const m = empty();
const ch = newChannel({ name: "FIRE", rxHz: 154430000, txHz: 154430000, mode: "fm" });
m.channels.push(ch);
m.fireTones.push(newFireTone("ENGINE 1"), { ...newFireTone("LONG"), b: 0 },
	{ ...newFireTone("NEW DTMF"), dtmf: "1234" },		// typed in the editor: the default tones are still there
	{ ...newFireTone("READ DTMF"), a: 0, b: 0, aS: 0, bS: 0, dtmf: "A*#9" });	// read back from the radio
const form = channelForm(m, (k) => k, { record: ch });
const el = form.find((f) => f.key === "fire").render();
const text = el.all("fire-pick-hz").map((x) => x.textContent);
check("a two-tone department shows both tones", text[0] === "349.0 / 600.9", text[0]);
check("a long tone shows its tone", text[1] === "349.0", text[1]);
check("a DTMF page just entered shows its code, not Hz", text[2] === "DTMF 1234", text[2]);
check("a DTMF page read from a codeplug shows its code", text[3] === "DTMF A*#9", text[3]);
const rows = el.all("fire-pick");
const search = el.all("fire-search")[0];
search.value = "a*#9";
(search.on.input ?? search.oninput)({ target: search });
check("searching a DTMF code finds its department", rows.map((r) => r.hidden).join() === "true,true,true,false", rows.map((r) => r.hidden).join());
const mute = form.find((f) => f.key === "fireMute");
check("an FM channel has the Speaker list", mute?.type === "select" && mute.label === "editor.col.fire_mute", JSON.stringify(mute));
const opts = JSON.stringify(mute?.options?.(ch));
check("it offers the three modes", opts === '[[0,"editor.fire.mute0"],[1,"editor.fire.mute1"],[2,"editor.fire.mute2"]]', opts);
check("it has its help text", mute?.help === "editor.fire.mute_help", mute?.help);
check("it shows on an FM channel and not on a DMR one", !!mute?.show(ch, () => undefined) && !mute.show(newChannel({ mode: "dmr" }), () => undefined), "show()");
check("it is in the Fire tones group", form.slice(0, form.indexOf(mute)).filter((f) => f.group).pop()?.group === "editor.form.fire", "group");
// no departments in the codeplug: nothing to pick, and the list only where it is still set, so it can be turned off
const bare = empty();
const keysOf = (r) => channelForm(bare, (k) => k, { record: r }).filter((f) => ["fire", "fireMute"].includes(f.key) || f.group === "editor.form.fire").map((f) => f.key ?? "group").join();
for (const [mode, want] of [[0, ""], [1, "group,fireMute"], [2, "group,fireMute"]]) {
	const got = keysOf(newChannel({ mode: "fm", fireMute: mode }));
	check(`no departments, mode ${mode}: ${want || "no fire tones group"}`, got === want, got);
}
console.log(failed ? `${failed} FAILED` : "all passed");
process.exit(failed ? 1 : 0);
