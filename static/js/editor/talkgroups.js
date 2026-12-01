// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 37): the Talkgroups and Contacts tabs of the Codeplug Editor. Both show the one contact
// table as a tree of folders: Conventional and Trunked (each trunked system a folder of its own), then groups (a
// folder of talkgroups, or of radios) and single entries. Talkgroups are the group and all call contacts, Contacts
// the private ones (radios). A group gives its members its mode, its trunked system and, for talkgroups, a timeslot.
// ctx: { model, t, h, button, change, refresh }
import { LIMITS } from "../codeplug/records.js?v=0182cf8f34";
import { newContact, remove } from "../codeplug/model.js?v=2a7f701f7a";
import { ID_RANGES, MODES } from "../codeplug/contactmodes.js?v=1fee985559";
import { TRUNK } from "../codeplug/kpg.js?v=18d58e51a7";
import { isTalkgroup, newFolder, removeFolder, FOLDERS_MAX, FOLDER_NAME_MAX } from "../codeplug/contactfolders.js?v=689ff22894";

const TRUNK_MODE = { p25t: "p25", dmrt: "dmr" };
// What is selected in each tab: { type: "section", trunked } | { type: "system", sys } | { type: "folder", f } |
// { type: "single", c }
const sel = { tg: { type: "section", trunked: false }, unit: { type: "section", trunked: false } };
const open = new WeakSet();		// the folders and systems shown open
const closed = new Set();		// "conv" / "trunk": the sections shown closed

// The trunked systems a tree shows: the Mode/Channel tab's trunked systems, then any other a contact or folder names
function trunkSystems(m) {
	const out = [];
	for (const s of m.w2systems ?? []) {
		if (TRUNK[s.proto] && s.trunk && (m.systems ?? []).includes(s.trunk) && !out.some((x) => x.sys === s.trunk))
			out.push({ sys: s.trunk, name: s.name, mode: TRUNK_MODE[s.proto] });
	}
	for (const x of [...m.contacts, ...(m.folders ?? [])]) {
		if (x.trunk && (m.systems ?? []).includes(x.trunk) && !out.some((y) => y.sys === x.trunk))
			out.push({ sys: x.trunk, name: x.trunk.name || `System ${x.trunk.number}`, mode: x.mode ?? "any" });
	}
	return out;
}

export function talkgroupsTab(ctx, kind) {
	const { model: m, t, h, button, change } = ctx;
	m.folders ??= [];
	const tk = (k, v) => t(`editor.w2c.${k}`, v);
	const edit = (fn) => change(t("editor.undo.edit"), fn);
	const redraw = () => ctx.refresh();
	const mine = (c) => (kind === "tg") === isTalkgroup(c);
	const systems = trunkSystems(m);
	const sysName = (s) => systems.find((x) => x.sys === s)?.name ?? s?.name ?? "";
	const range = (mode) => ID_RANGES[mode ?? "any"][kind === "tg" ? "group" : "private"];

	// The selection, checked against what the model holds now (an undo can take it away)
	let at = sel[kind];
	if ((at.type === "folder" && !m.folders.includes(at.f)) || (at.type === "single" && !m.contacts.includes(at.c)) ||
	    (at.type === "system" && !systems.some((x) => x.sys === at.sys)))
		at = sel[kind] = { type: "section", trunked: false };
	const pick = (node) => { sel[kind] = node; if (node.f) open.add(node.f); if (node.sys) open.add(node.sys); redraw(); };
	const isSel = (node) => at.type === node.type && at.f === node.f && at.c === node.c && at.sys === node.sys &&
		(node.type !== "section" || at.trunked === node.trunked);

	// Where a node puts what is made in it: its trunked system (null: conventional) and its folder
	const place = (node) => node.type === "folder" ? { trunk: node.f.trunk, folder: node.f }
		: node.type === "single" ? { trunk: node.c.trunk ?? null, folder: node.c.folder ?? null }
		: { trunk: node.type === "system" ? node.sys : null, folder: null };

	// ── The tree ──
	const folders = (trunk) => m.folders.filter((f) => f.kind === kind && (f.trunk ?? null) === trunk);
	const singles = (trunk) => m.contacts.filter((c) => mine(c) && !c.folder && (c.trunk ?? null) === trunk);
	const members = (f) => m.contacts.filter((c) => c.folder === f);
	const modePill = (mode) => (mode && mode !== "any" ? h("span", { class: `w2-pill w2-pill-${mode}` }, mode.toUpperCase()) : null);
	const label = (c) => `${c.type === "all" ? tk("all_call") : c.id} · ${c.name}`;
	const rows = [];
	const row = (depth, text, node, { folder = false, count = null, mode = null, toggle = null } = {}) => {
		const b = h("button", { type: "button", class: "w2-tree-row" + (isSel(node) ? " w2-sel" : ""), style: `padding-left: ${0.5 + depth * 1.1}rem`,
			"aria-expanded": toggle ? String(toggle.isOpen) : false, onclick: () => pick(node) },
			h("span", { class: "w2-twisty", onclick: toggle ? (e) => { e.stopPropagation(); toggle.flip(); redraw(); } : null }, toggle ? (toggle.isOpen ? "▾" : "▸") : ""),
			h("span", { class: folder ? "w2-ico-folder" : "w2-ico-item", "aria-hidden": "true" }),
			h("span", { class: "w2-tree-name" }, text), modePill(mode), count != null ? h("span", { class: "w2-tree-count" }, String(count)) : null);
		rows.push(b);
	};
	const branch = (depth, trunk) => {
		for (const f of folders(trunk)) {
			const isOpen = open.has(f);
			const ms = members(f);
			row(depth, f.name, { type: "folder", f }, { folder: true, count: ms.length, mode: trunk ? null : f.mode,
				toggle: { isOpen, flip: () => (isOpen ? open.delete(f) : open.add(f)) } });
			if (isOpen) for (const c of ms) row(depth + 1, label(c), { type: "single", c });
			if (isOpen && !ms.length) rows.push(h("p", { class: "small muted w2-tree-empty", style: `margin-left: ${2.6 + depth * 1.1}rem` }, tk("empty_group")));
		}
		for (const c of singles(trunk)) row(depth, label(c), { type: "single", c }, { mode: trunk ? null : c.mode });
	};
	const conv = !closed.has("conv"), trk = !closed.has("trunk");
	const nConv = m.contacts.filter((c) => mine(c) && !c.trunk).length;
	row(0, tk("conventional"), { type: "section", trunked: false }, { folder: true, count: nConv,
		toggle: { isOpen: conv, flip: () => (conv ? closed.add("conv") : closed.delete("conv")) } });
	if (conv) branch(1, null);
	row(0, tk("trunked"), { type: "section", trunked: true }, { folder: true, count: m.contacts.filter((c) => mine(c) && c.trunk).length,
		toggle: { isOpen: trk, flip: () => (trk ? closed.add("trunk") : closed.delete("trunk")) } });
	if (trk) {
		for (const s of systems) {
			const isOpen = open.has(s.sys);
			row(1, s.name, { type: "system", sys: s.sys }, { folder: true, mode: s.mode,
				count: m.contacts.filter((c) => mine(c) && c.trunk === s.sys).length,
				toggle: { isOpen, flip: () => (isOpen ? open.delete(s.sys) : open.add(s.sys)) } });
			if (isOpen) branch(2, s.sys);
		}
		if (!systems.length) rows.push(h("p", { class: "small muted w2-tree-empty" }, tk("no_trunked")));
	}
	const tree = h("div", { class: "w2-col w2-narrow w2-tree" }, h("h3", {}, t(kind === "tg" ? "editor.tab.talkgroups" : "editor.tab.w2contacts")),
		h("div", { class: "w2-tree-rows", role: "tree" }, ...rows),
		h("p", { class: "small muted" }, tk(kind === "tg" ? "tree_help_tg" : "tree_help_unit")));

	// ── Shared pieces of the right side ──
	const field = (lbl, el) => h("div", { class: "form-row" }, h("label", {}, lbl), el);
	const err = h("p", { class: "small w2-err" });
	const textIn = (value, max, onSet) => {
		const el = h("input", { type: "text", value: value ?? "", maxlength: max });
		el.addEventListener("change", () => onSet(el.value.trim(), el));
		return el;
	};
	const select = (opts, value, onSet) => {
		const el = h("select", {}, ...opts.map(([v, txt]) => h("option", { value: String(v) }, txt)));
		el.value = String(value);
		el.addEventListener("change", () => onSet(el.value));
		return el;
	};
	const modeSel = (value, onSet) => select(MODES.map((x) => [x, x === "any" ? tk("mode_any") : x.toUpperCase()]), value ?? "any", onSet);
	const tsSel = (value, onSet, own) => select([[0, own], [1, "TS1"], [2, "TS2"]], value ?? 0, (v) => onSet(Number(v)));
	const zoneSel = (value, onSet) => select([["", tk("zone_none")], ...m.zones.map((z, i) => [i, z.name])],
		value && m.zones.includes(value) ? m.zones.indexOf(value) : "", (v) => onSet(v === "" ? null : m.zones[Number(v)]));
	// An ID as typed: a number in the mode's range, else null (the error says why)
	const idOf = (s, mode) => {
		const n = Number(s), r = range(mode);
		if (!(Number.isInteger(n) && n >= r[0] && n <= r[1])) {
			err.textContent = tk("id_bad", { min: r[0], max: r[1], mode: (mode ?? "any") === "any" ? tk("mode_any") : mode.toUpperCase() });
			return null;
		}
		err.textContent = "";
		return n;
	};
	const usedBy = (c) => {
		const ch = m.channels.filter((x) => x.contact === c).length, lists = m.rxLists.filter((l) => l.contacts.includes(c)).length;
		return ch || lists ? [ch ? tk("used_channels", { n: ch }) : null, lists ? tk("used_lists", { n: lists }) : null].filter(Boolean).join(", ") : "—";
	};
	const crumbs = (...parts) => h("p", { class: "small muted" }, [t(kind === "tg" ? "editor.tab.talkgroups" : "editor.tab.w2contacts"), ...parts].join(" › "));
	const full = () => m.contacts.length >= LIMITS.contacts;
	const makeEntry = (where, name, id, mode, extra = {}) => {
		const c = newContact({ name, id, type: kind === "tg" ? "group" : "private", timeslot: 0, ...extra });
		const md = where.folder?.mode && where.folder.mode !== "any" ? where.folder.mode : mode;
		if (md && md !== "any") c.mode = md;
		if (where.trunk) c.trunk = where.trunk;
		if (where.folder) {
			c.folder = where.folder;
			if (kind === "tg" && where.folder.ts) c.timeslot = where.folder.ts;
		}
		return c;
	};

	// The New box: a single entry or a group, made in the node selected
	const newBox = (where) => {
		const box = h("div", { class: "w2-box" });
		const state = { group: false, mode: where.folder?.mode ?? (where.trunk ? systems.find((s) => s.sys === where.trunk)?.mode : "any") ?? "any" };
		const groupCk = h("input", { type: "checkbox", id: `w2c-new-group-${kind}` });
		const nameIn = h("input", { type: "text", maxlength: 16, placeholder: tk("name") });
		const idIn = h("input", { type: "text", maxlength: 8, inputmode: "numeric", placeholder: kind === "tg" ? tk("talkgroup") : tk("unit_id") });
		const mSel = modeSel(state.mode, (v) => { state.mode = v; });
		mSel.disabled = !!where.trunk || !!where.folder;
		groupCk.disabled = !!where.folder;
		groupCk.addEventListener("change", () => { idIn.disabled = groupCk.checked; });
		const create = () => {
			const name = nameIn.value.trim();
			if (!name) return void (err.textContent = tk("name_needed"));
			if (groupCk.checked) {
				if (m.folders.length >= FOLDERS_MAX) return void (err.textContent = tk("folders_full", { max: FOLDERS_MAX }));
				edit(() => {
					const f = newFolder({ name: name.slice(0, FOLDER_NAME_MAX), kind, mode: where.trunk ? "any" : state.mode, trunk: where.trunk });
					m.folders.push(f);
					sel[kind] = { type: "folder", f };
					open.add(f);
				});
				return;
			}
			if (full()) return void (err.textContent = tk("contacts_full", { max: LIMITS.contacts }));
			const id = idOf(idIn.value.trim(), where.folder?.mode ?? state.mode);
			if (id == null) return;
			edit(() => {
				const c = makeEntry(where, name, id, state.mode);
				m.contacts.push(c);
				sel[kind] = where.folder ? { type: "folder", f: where.folder } : { type: "single", c };
			});
		};
		box.append(h("h4", {}, where.folder ? tk(kind === "tg" ? "add_to" : "add_unit_to", { name: where.folder.name }) : tk(kind === "tg" ? "new_tg" : "new_unit")),
			h("div", { class: "form-grid" },
				where.folder ? null : h("div", { class: "form-row" }, h("label", { for: groupCk.id }, groupCk, " ", tk(kind === "tg" ? "is_group_tg" : "is_group_unit"))),
				field(tk("name"), nameIn), field(tk("mode"), mSel), field(kind === "tg" ? tk("talkgroup") : tk("unit_id"), idIn)),
			h("div", { class: "w2-btns" }, button(tk("create"), create, { primary: true })));
		return box;
	};

	// ── The right side for what is selected ──
	let right;
	if (at.type === "folder") {
		const f = at.f, ms = members(f);
		const nameIn = textIn(f.name, FOLDER_NAME_MAX, (v, el) => (v ? edit(() => { f.name = v; }) : void (el.value = f.name)));
		const settings = [field(tk("name"), nameIn)];
		if (!f.trunk) {
			settings.push(field(tk("mode"), modeSel(f.mode, (v) => edit(() => {
				f.mode = v;
				for (const c of ms) if (v === "any") delete c.mode; else c.mode = v;	// the group's mode is every member's
			}))));
		}
		if (kind === "tg") {
			settings.push(field(tk("timeslot_all"), tsSel(f.ts, (v) => edit(() => {
				f.ts = v;
				if (v) for (const c of ms) c.timeslot = v;
			}), tk("ts_own"))));
		} else {
			settings.push(field(tk("zone_all"), zoneSel(null, (z) => edit(() => { for (const c of ms) { if (z) c.zone = z; else delete c.zone; } }))));
		}
		const memberRow = (c, i) => {
			const idCell = textIn(c.type === "all" ? "" : c.id, 8, (v, el) => {
				const n = idOf(v, c.mode);
				if (n == null) return void (el.value = c.id);
				edit(() => { c.id = n; });
			});
			idCell.disabled = c.type === "all";
			const nm = textIn(c.name, 16, (v, el) => (v ? edit(() => { c.name = v; }) : void (el.value = c.name)));
			const last = kind === "tg" ? tsSel(c.timeslot, (v) => edit(() => { c.timeslot = v; }), "—")
				: zoneSel(c.zone, (z) => edit(() => { if (z) c.zone = z; else delete c.zone; }));
			return h("tr", {}, h("td", {}, String(i + 1)), h("td", {}, idCell), h("td", {}, nm), h("td", {}, last),
				kind === "tg" ? h("td", {}, usedBy(c)) : null,
				h("td", {}, button(tk("delete"), () => edit(() => remove(m, "contacts", [c])), { quiet: true })));
		};
		const table = h("table", { class: "w2-list w2-edit" },
			h("thead", {}, h("tr", {}, h("th", {}, "#"), h("th", {}, kind === "tg" ? tk("talkgroup") : tk("unit_id")), h("th", {}, tk("name")),
				h("th", {}, kind === "tg" ? tk("timeslot") : tk("zone")), kind === "tg" ? h("th", {}, tk("used_by")) : null, h("th", {}, ""))),
			h("tbody", {}, ...ms.map(memberRow)));
		// A run of talkgroups at once: from, to, each named "<group> <n>"
		const fromIn = h("input", { type: "text", maxlength: 8, inputmode: "numeric", placeholder: tk("from"), size: 6 });
		const toIn = h("input", { type: "text", maxlength: 8, inputmode: "numeric", placeholder: tk("to"), size: 6 });
		const addRange = () => {
			const a = idOf(fromIn.value.trim(), f.mode), b = a == null ? null : idOf(toIn.value.trim(), f.mode);
			if (a == null || b == null) return;
			const lo = Math.min(a, b), hi = Math.max(a, b);
			if (hi - lo + 1 > 100) return void (err.textContent = tk("range_big"));
			if (m.contacts.length + (hi - lo + 1) > LIMITS.contacts) return void (err.textContent = tk("contacts_full", { max: LIMITS.contacts }));
			edit(() => {
				for (let n = lo; n <= hi; n++) {
					if (ms.some((c) => c.id === n)) continue;
					m.contacts.push(makeEntry({ trunk: f.trunk, folder: f }, `${f.name} ${n}`.slice(0, 16), n, f.mode));
				}
			});
		};
		right = h("div", { class: "w2-col" },
			crumbs(f.trunk ? tk("trunked") : tk("conventional"), ...(f.trunk ? [sysName(f.trunk)] : []), f.name),
			h("div", { class: "w2-box" }, h("h4", {}, tk(kind === "tg" ? "group_tg" : "group_unit"), h("span", { class: "small muted" }, `  ${ms.length}`)),
				h("div", { class: "form-grid" }, ...settings),
				h("div", { class: "w2-btns" }, button(tk("delete_group"), () => edit(() => removeFolder(m, f, (cs) => remove(m, "contacts", cs))), { danger: true })),
				h("p", { class: "small muted" }, tk(kind === "tg" ? "group_help_tg" : "group_help_unit"))),
			h("div", { class: "w2-box" }, h("div", { class: "w2-scroll" }, table), err,
				kind === "tg" ? h("div", { class: "w2-btns" }, fromIn, toIn, button(tk("add_range"), addRange, { disabled: full() })) : null),
			newBox({ trunk: f.trunk, folder: f }));
	} else if (at.type === "single") {
		const c = at.c;
		const nameIn = textIn(c.name, 16, (v, el) => (v ? edit(() => { c.name = v; }) : void (el.value = c.name)));
		const idIn = textIn(c.type === "all" ? "" : c.id, 8, (v, el) => {
			const n = idOf(v, c.mode);
			if (n == null) return void (el.value = c.id);
			edit(() => { c.id = n; });
		});
		idIn.disabled = c.type === "all";
		const groups = m.folders.filter((f) => f.kind === kind && (f.trunk ?? null) === (c.trunk ?? null));
		const moveSel = select([["", tk("no_group")], ...groups.map((f, i) => [i, f.name])], c.folder ? groups.indexOf(c.folder) : "", (v) => edit(() => {
			const f = v === "" ? null : groups[Number(v)];
			if (!f) { delete c.folder; return; }
			c.folder = f;
			if (f.mode && f.mode !== "any") c.mode = f.mode;
			if (kind === "tg" && f.ts) c.timeslot = f.ts;
		}));
		const fields = [field(tk("name"), nameIn), field(kind === "tg" ? tk("talkgroup") : tk("unit_id"), idIn)];
		if (!c.trunk && !c.folder) fields.push(field(tk("mode"), modeSel(c.mode, (v) => edit(() => { if (v === "any") delete c.mode; else c.mode = v; }))));
		if (kind === "tg") fields.push(field(tk("timeslot"), tsSel(c.timeslot, (v) => edit(() => { c.timeslot = v; }), "—")));
		else fields.push(field(tk("zone"), zoneSel(c.zone, (z) => edit(() => { if (z) c.zone = z; else delete c.zone; }))));
		fields.push(field(tk("group"), moveSel));
		right = h("div", { class: "w2-col" },
			crumbs(c.trunk ? tk("trunked") : tk("conventional"), ...(c.trunk ? [sysName(c.trunk)] : []), ...(c.folder ? [c.folder.name] : []), c.name),
			h("div", { class: "w2-box" }, h("h4", {}, c.name, h("span", { class: "small muted" }, kind === "tg" ? `  ${usedBy(c)}` : "")),
				h("div", { class: "form-grid" }, ...fields), err,
				h("div", { class: "w2-btns" }, button(tk("delete"), () => edit(() => remove(m, "contacts", [c])), { danger: true }))));
	} else {
		const trunk = at.type === "system" ? at.sys : null;
		const title = at.type === "system" ? sysName(at.sys) : tk(at.trunked ? "trunked" : "conventional");
		right = h("div", { class: "w2-col" },
			crumbs(...(at.type === "system" ? [tk("trunked"), title] : [title])),
			at.type === "section" && at.trunked
				? h("div", { class: "w2-box" }, h("p", { class: "muted" }, systems.length ? tk("pick_system") : tk("no_trunked")))
				: newBox({ trunk, folder: null }),
			err);
	}
	return h("div", { class: "w2-kpg" }, tree, right);
}

// W2WFP (w2wfp.md 37.3): a channel's contact list and private calls, for its edit box in Mode/Channel
export function contactListEdit(ctx, c, edit) {
	const { model: m, t, h } = ctx;
	const lists = (m.folders ?? []).filter((f) => f.kind === "unit");
	const listSel = h("select", {}, h("option", { value: "" }, t("editor.w2c.clist_none")),
		...lists.map((f, i) => h("option", { value: String(i) }, f.name)));
	listSel.value = c.clist && lists.includes(c.clist) ? String(lists.indexOf(c.clist)) : "";
	listSel.addEventListener("change", () => edit(null, () => {
		c.clist = listSel.value === "" ? null : lists[Number(listSel.value)];
		if (!c.clist) c.privCalls = false;
	}));
	const priv = h("input", { type: "checkbox", id: "w2-privcalls", disabled: !c.clist });
	priv.checked = !!c.privCalls;
	priv.addEventListener("change", () => edit(null, () => { c.privCalls = priv.checked; }));
	return h("div", { class: "form-grid" },
		h("div", { class: "form-row" }, h("label", {}, t("editor.w2c.clist")), listSel),
		h("div", { class: "form-row" }, h("label", { for: "w2-privcalls" }, priv, " ", t("editor.w2c.priv_calls"))),
		h("p", { class: "small muted" }, t("editor.w2c.clist_help")));
}
