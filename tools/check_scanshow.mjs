// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The Scan tab's Scan display (static/js/editor/scan.js): none stored shows the zone and SCANNING, as the radio does from
// cp38 on, and every choice is stored as such and read back from the image. A minimal DOM stands in for the browser. Run
// from the repository root:
//
//     node tools/check_scanshow.mjs
import { scanTab } from "../static/js/editor/scan.js";
import { decode, empty, encode } from "../static/js/codeplug/model.js";

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${got}`));
	if (!ok) failed++;
};
const h = (tag, attrs, ...kids) => ({ tag, attrs, kids: kids.flat(9), on: {}, value: attrs.value ?? "",
	addEventListener(k, f) { this.on[k] = f; } });
const find = (n, f) => n?.kids && (f(n) ? n : n.kids.reduce((r, k) => r || find(k, f), null));
// The Scan display's select, drawn from the model
const show = (m) => find(scanTab({ model: m, t: (k) => k, h, button: (x) => h("button", {}, x),
	change: (_, fn) => fn(), refresh() {} }), (n) => n.tag === "select" &&
	n.kids.some((o) => o.kids?.includes("editor.w2s.show_static")));
const label = (s) => s.kids.find((o) => o.attrs.value === s.value)?.kids[0];
const again = (m) => { const r = decode(encode(m)); return r.model ?? r; };

let m = empty();
check("none stored: the zone and SCANNING", label(show(m)) === "editor.w2s.show_search", label(show(m)));
for (const [value, key] of [["0", "editor.w2s.show_static"], ["1", "editor.w2s.show_search"], ["2", "editor.w2s.show_each"]]) {
	const s = show(m);
	s.value = value;
	s.on.change();
	m = again(m);
	check(`${key} is stored`, m.general?.scanShow === Number(value), m.general?.scanShow);
	check(`${key} is shown again`, label(show(m)) === key, label(show(m)));
}
process.exit(failed ? 1 : 0);
