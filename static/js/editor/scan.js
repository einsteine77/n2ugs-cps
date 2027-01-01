// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 18): the Scan tab of the Codeplug Editor, in the KPG style.
//   The Scan List table (add, delete, rename); the selected list's Channel List (add, delete, move); and the list's
//   settings: Priority 1 and Priority 2 (None, a channel, or the selected channel), the Revert channel PTT transmits on
//   during a scan, and the timing: dwell, dropout delay and look-back time.
//   N2UGS: no zone names a list. A zone scan uses the first list (by number) that holds the channel the radio is on;
//   a channel in no list scans its zone.
// ctx: { model, t, h, button, change, refresh }
import { LIMITS } from "../codeplug/records.js?v=35cfc1ecc9";
import { LISTS_MAX, CHANNELS_MAX, PRI, REVERT, newScanList } from "../codeplug/scanlists.js?v=d1a6c1bbb1";

const sel = { list: 0 };
const OLD_DWELL = 250;
const revertKey = (r) => "editor.w2s.revert_" + r;
const priKey = (k) => "editor.w2s.pri_" + k;

// A list table: rows [cells], the selected index, onPick(i)
function table(h, heads, rows, at, onPick) {
	return h("table", { class: "w2-list" },
		h("thead", {}, h("tr", {}, ...heads.map((x) => h("th", {}, x)))),
		h("tbody", {}, ...rows.map((cells, i) => {
			const tr = h("tr", { class: i === at ? "w2-sel" : "", tabindex: "0" }, ...cells.map((x) => h("td", {}, x)));
			tr.addEventListener("click", () => onPick(i));
			return tr;
		})));
}

export function scanTab(ctx) {
	const { model: m, t, h, button, change } = ctx;
	m.scanLists ??= [];
	const lists = m.scanLists;
	if (sel.list >= lists.length) sel.list = Math.max(0, lists.length - 1);
	const l = lists[sel.list];
	const redraw = () => ctx.refresh();
	const edit = (fn) => change(t("editor.undo.edit"), fn);

	// The zones a channel is in, for the table: a list takes channels from any zone
	const zoneOf = (c) => m.zones.find((z) => z.channels.includes(c))?.name ?? "—";

	const addList = () => edit(() => {
		if (lists.length >= LISTS_MAX) return false;
		let n = 1;
		while (lists.some((x) => x.name === `${t("editor.w2s.list")} ${n}`)) n++;
		lists.push(newScanList({ name: `${t("editor.w2s.list")} ${n}` }));	// no dwell: the radio's own speed
		sel.list = lists.length - 1;
	});
	const delList = () => l && edit(() => { lists.splice(sel.list, 1); });
	// N2UGS: up to cp37 every new list got a 250 ms dwell here, ten times the radio's own. It can't be told from 250 ms
	// somebody chose, so it is offered, not changed
	const slow = lists.filter((x) => x.dwell === OLD_DWELL);
	const slowNote = slow.length ? [h("div", { class: "w2-note" },
		h("p", { class: "small" }, t("editor.w2s.slow", { n: slow.length })),
		button(t("editor.w2s.slow_fix"), () => edit(() => { for (const x of slow) x.dwell = null; })))] : [];
	const nameIn = h("input", { type: "text", value: l?.name ?? "", maxlength: 16, disabled: !l });
	nameIn.addEventListener("change", () => l && edit(() => { l.name = nameIn.value.trim() || l.name; }));

	// W2WFP (w2wfp.md 19): what every scan does, list or zone: resume after transmit, and the static scan screen
	const g = m.general ?? {};
	const setG = (k, v) => edit(() => { m.general = { ...m.general, [k]: v }; });
	const resumeIn = h("input", { type: "text", value: g.scanResume ?? "", maxlength: 2, inputmode: "numeric", placeholder: "5" });
	resumeIn.addEventListener("change", () => {
		const v = resumeIn.value.trim(), n = Number(v);
		if (v !== "" && !(Number.isInteger(n) && n >= 0 && n <= 60)) return void (resumeIn.value = g.scanResume ?? "");
		setG("scanResume", v === "" ? null : n);
	});
	const showSel = h("select", {}, h("option", { value: "1" }, t("editor.w2s.show_search")), h("option", { value: "2" }, t("editor.w2s.show_each")), h("option", { value: "0" }, t("editor.w2s.show_static")));
	showSel.value = String(g.scanShow ?? 1);	// N2UGS: 1 (each channel up to cp37) or none: the zone and SCANNING from cp38 on
	showSel.addEventListener("change", () => setG("scanShow", Number(showSel.value)));
	const all = h("div", { class: "w2-box" }, h("h4", {}, t("editor.w2s.all_title")),
		h("div", { class: "form-grid" },
			h("div", { class: "form-row" }, h("label", {}, t("editor.w2s.resume")), resumeIn),
			h("div", { class: "form-row" }, h("label", {}, t("editor.w2s.show")), showSel)),
		h("p", { class: "small muted" }, t("editor.w2s.all_help")));

	const left = h("div", { class: "w2-col w2-narrow" },
		h("h3", {}, t("editor.w2s.list_title")),
		h("p", { class: "small muted" }, t("editor.w2s.rule_help")),
		...slowNote,
		table(h, [t("editor.w2k.no"), t("editor.w2s.name"), t("editor.w2k.ch")],
			lists.map((x, i) => [String(i + 1), x.name, String(x.channels.length)]), sel.list, (i) => { sel.list = i; redraw(); }),
		h("div", { class: "form-row" }, h("label", {}, t("editor.w2s.name")), nameIn),
		h("div", { class: "w2-btns" }, button(t("editor.w2k.add"), addList), button(t("editor.w2k.delete"), delList, { disabled: !l })),
		all);
	if (!l) {
		return h("div", { class: "w2-kpg" }, left,
			h("div", { class: "w2-col" }, h("p", { class: "muted" }, t("editor.w2s.no_lists"))));
	}

	// The list's channels
	const addSelect = h("select", {}, ...m.channels.filter((c) => !l.channels.includes(c))
		.map((c, i) => h("option", { value: String(i) }, `${c.name} (${zoneOf(c)})`)));
	const addCh = () => edit(() => {
		const c = m.channels.filter((x) => !l.channels.includes(x))[Number(addSelect.value)];
		if (!c || l.channels.length >= CHANNELS_MAX) return false;
		l.channels.push(c);
	});
	const pickAdd = h("div", { class: "w2-btns" },
		addSelect, button(t("editor.w2s.add_channel"), addCh, { disabled: !m.channels.some((c) => !l.channels.includes(c)) }));
	const at = Math.min(sel.entry ?? 0, Math.max(0, l.channels.length - 1));
	const move = (d) => {
		const j = at + d;
		if (j < 0 || j >= l.channels.length) return;
		edit(() => {
			[l.channels[at], l.channels[j]] = [l.channels[j], l.channels[at]];
			sel.entry = j;
		});
	};
	const removeCh = () => l.channels.length && edit(() => {
		const c = l.channels[at];
		l.channels.splice(at, 1);
		// a priority channel that leaves the list is no priority channel any more (the Problems tab would say so)
		for (const p of [l.p1, l.p2]) if (p?.kind === "channel" && p.ch === c) { p.kind = "none"; p.ch = null; }
	});
	const middle = h("div", { class: "w2-col w2-narrow" },
		h("h3", {}, t("editor.w2s.channel_list"), h("span", { class: "small muted" }, `  ${t("editor.w2k.total")} ${l.channels.length}/${CHANNELS_MAX}`)),
		table(h, [t("editor.w2k.no"), t("editor.w2k.channel_name"), t("editor.w2s.zone")],
			l.channels.map((c, i) => [String(i + 1), c.name, zoneOf(c)]), at, (i) => { sel.entry = i; redraw(); }),
		pickAdd,
		h("div", { class: "w2-btns" }, button(t("editor.w2k.delete"), removeCh, { disabled: !l.channels.length }),
			button("↑", () => move(-1), { disabled: at <= 0 }), button("↓", () => move(1), { disabled: at >= l.channels.length - 1 })));

	// Priority channels, revert channel and timing
	const priRow = (label, key) => {
		const p = l[key] ?? { kind: "none", ch: null };
		const kindSel = h("select", {}, ...PRI.map((k) => h("option", { value: k }, t(priKey(k)))));
		kindSel.value = p.kind ?? "none";
		const chSel = h("select", {}, ...l.channels.map((c, i) => h("option", { value: String(i) }, `${i + 1}: ${c.name}`)));
		chSel.value = String(Math.max(0, l.channels.indexOf(p.ch)));
		chSel.disabled = p.kind !== "channel";
		kindSel.addEventListener("change", () => edit(() => {
			l[key] = { kind: kindSel.value, ch: kindSel.value === "channel" ? (l.channels[0] ?? null) : null };
		}));
		chSel.addEventListener("change", () => edit(() => { l[key] = { kind: "channel", ch: l.channels[Number(chSel.value)] ?? null }; }));
		return h("div", { class: "form-row" }, h("label", {}, label), h("div", { class: "w2-inline" }, kindSel, chSel));
	};
	const revSel = h("select", {}, ...REVERT.map((r) => h("option", { value: r }, t(revertKey(r)))));
	revSel.value = l.revert ?? "selected";
	revSel.addEventListener("change", () => edit(() => { l.revert = revSel.value; }));
	const numIn = (key, value, min, max, label, placeholder) => {
		const el = h("input", { type: "text", value: value ?? "", maxlength: 5, inputmode: "numeric", placeholder });
		el.addEventListener("change", () => {
			const v = el.value.trim(), n = Number(v);
			if (v !== "" && !(Number.isInteger(n) && n >= min && n <= max)) return void (el.value = l[key] ?? "");
			edit(() => { l[key] = v === "" ? null : n; });
		});
		return h("div", { class: "form-row" }, h("label", {}, label), el);
	};
	const right = h("div", { class: "w2-col" },
		h("div", { class: "w2-box" }, h("h4", {}, t("editor.w2s.priority")),
			h("div", { class: "form-grid" }, priRow(t("editor.w2s.p1"), "p1"), priRow(t("editor.w2s.p2"), "p2")),
			h("p", { class: "small muted" }, t("editor.w2s.priority_help"))),
		h("div", { class: "w2-box" }, h("h4", {}, t("editor.w2s.revert")),
			h("div", { class: "form-grid" }, h("div", { class: "form-row" }, h("label", {}, t("editor.w2s.revert")), revSel)),
			h("p", { class: "small muted" }, t(revertKey(l.revert ?? "selected") + "_help"))),
		h("div", { class: "w2-box" }, h("h4", {}, t("editor.w2s.timing")),
			h("div", { class: "form-grid" },
				numIn("dwell", l.dwell, 20, 10000, t("editor.w2s.dwell"), t("editor.w2s.radio_own")),
				numIn("dropout", l.dropout, 0, 30000, t("editor.w2s.dropout"), t("editor.w2s.radio_own")),
				// Look-back has no radio setting: empty is 2000 ms with a priority channel, and never while holding a call
				numIn("lookback", l.lookback, 0, 60000, t("editor.w2s.lookback"), "2000"),
				numIn("lookbackB", l.lookbackB, 0, 60000, t("editor.w2s.lookbackB"), t("editor.w2s.never"))),
			h("p", { class: "small muted" }, t("editor.w2s.timing_help"))),
		h("p", { class: "small muted" }, t("editor.w2s.zone_help")));
	return h("div", { class: "w2-kpg" }, left, middle, right);
}
