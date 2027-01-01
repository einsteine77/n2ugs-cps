// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The speed of scan lists (static/js/editor/scan.js): a new list has no dwell of its own, so it scans at the radio's
// speed; lists with the old 250 ms are offered the radio's speed and changed only when asked; other times stay. Run
// from the repository root:
//
//     node tools/check_scanspeed.mjs
import { scanTab } from "../static/js/editor/scan.js";
import { decode, empty, encode } from "../static/js/codeplug/model.js";

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${JSON.stringify(got)}`));
	if (!ok) failed++;
};
const h = (tag, attrs, ...kids) => ({ tag, attrs, kids: kids.flat(9), on: {}, value: attrs.value ?? "",
	addEventListener(k, f) { this.on[k] = f; } });
const find = (n, f) => n?.kids && (f(n) ? n : n.kids.reduce((r, k) => r || find(k, f), null));
const tab = (m) => scanTab({ model: m, t: (k, v) => (v ? `${k} ${v.n}` : k), h,
	button: (x, go) => ({ ...h("button", {}, x), go }), change: (_, fn) => fn(), refresh() {} });
const press = (m, key) => find(tab(m), (n) => n.tag === "button" && n.kids.includes(key))?.go;
const again = (m) => { const r = decode(encode(m)); return r.model ?? r; };
const dwells = (m) => m.scanLists.map((l) => l.dwell);

let m = empty();
press(m, "editor.w2k.add")();
press(m, "editor.w2k.add")();
press(m, "editor.w2k.add")();
check("a new list scans at the radio's speed", dwells(m).every((d) => d === null), dwells(m));
check("nothing to offer", !press(m, "editor.w2s.slow_fix"));
m.scanLists[0].dwell = 250;
m.scanLists[1].dwell = 400;
m = again(m);
check("the old 250 ms is kept until asked", dwells(m).join() === "250,400,", dwells(m));
check("one list is named", !!find(tab(m), (n) => n.kids?.includes("editor.w2s.slow 1")));
press(m, "editor.w2s.slow_fix")();
m = again(m);
check("cleared, the other time stays", dwells(m).join() === ",400,", dwells(m));
const dwellIn = (x) => find(find(tab(x), (n) => n.attrs?.class === "form-row" &&
	n.kids.some((k) => k.kids?.includes("editor.w2s.dwell"))), (n) => n.tag === "input");
for (const [v, want] of [["20", 20], ["19", 20], ["", null]]) {
	const el = dwellIn(m);
	el.value = v;
	el.on.change();
	check(`dwell "${v}" gives ${want}`, m.scanLists[2].dwell === want, m.scanLists[2].dwell);
}
process.exit(failed ? 1 : 0);
