// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// The Codeplug Editor's Systems tab and the modes' part of the Radio tab (docs/spec/channel-modes.md): systems of
// every type in one list, each edited in a dialog of its generic header and its type's fields, its entries (sites,
// channels, plan rows) in a table per class, and its secret behind a button. What a type holds comes from its mode
// module (codeplug/mode_*.js); no mode is named here.

import { formDialog, fallbackOptions, p25KeysNote } from "./views.js?v=b23c48b219";
import { specField, parseSpec, formatSpec, label } from "./modefields.js?v=d0798eeb21";
import { SYSTEM_TYPES, typeRow, typeName, offeredTypes, offeredKinds } from "../codeplug/modes.js?v=b5c0111e64";
import { newSystem, syncModes, SHARE, MODE_LIMITS, KEY_ALGS, KEY_MAX, keyAlg, keyBytes, validKeyHex, newKey, scramblerSeed, scramblerKeyHex } from "../codeplug/channelmodes.js?v=f2a90a5c1f";
import { SCRAMBLER_ALG, SCRAMBLER_KIND } from "../codeplug/mode_nxdn.js?v=eb0ec94f1b";
import { DMR_PRIV } from "../codeplug/records.js?v=35cfc1ecc9";
import { remove, assignNumbers } from "../codeplug/model.js?v=8e54b41c33";

const SHARE_LEVELS = [SHARE.off, SHARE.identity, SHARE.whole];

// --- The tab ---

export function systemsTab(api, features) {
	const { model: m, t, h, button } = api;
	const systems = [...(m.systems ?? [])].sort((a, b) => a.number - b.number);
	const types = offeredTypes(m, features);
	const pick = h("select", { "aria-label": t("editor.modes.type") }, ...types.map((x) => h("option", { value: String(x.id) }, t(`editor.mode_name.${x.token}`))));
	const full = systems.length >= MODE_LIMITS.systems;
	const parts = [
		h("p", { class: "small muted" }, t("editor.modes.intro")),
		types.length ? h("div", { class: "ed-bar" }, h("div", { class: "ed-actions" }, pick,
			button(t("editor.modes.add"), () => {
				const s = newSystem(m, Number(pick.value), newName(m, t));
				systemDialog(api, s, true);
			}, { disabled: full }))) : null,
	];
	if (!systems.length) parts.push(h("p", { class: "grid-empty muted" }, t("editor.empty.systems")));
	else {
		const head = ["#", t("editor.col.name"), t("editor.modes.type"), t("editor.modes.identity"), t("editor.modes.transmit"),
			t("editor.modes.sharing"), t("editor.modes.class.control"), t("editor.modes.secret"), t("editor.tab.channels"), ""];
		const rows = systems.map((s) => {
			const row = typeRow(s.type), mod = row?.module;
			const used = m.channels.filter((c) => c.system === s).length;
			const actions = mod ? [
				button(t("editor.modes.edit"), () => systemDialog(api, s, false), { quiet: true }),
			] : [];
			return h("tr", {},
				h("td", {}, String(s.number)), h("td", {}, s.name), h("td", {}, row ? t(`editor.mode_name.${row.token}`) : typeName(s.type)),
				h("td", {}, mod ? mod.identity(s.fields) : t("editor.modes.type_unknown")),
				h("td", {}, t(`editor.modes.tx${!s.tx ? 0 : mod?.noRegField && s.fields?.[mod.noRegField] ? 2 : 1}_short`)),
				h("td", {}, t(`editor.modes.share${s.sharing <= 2 ? s.sharing : 0}`)),
				h("td", {}, String(s.entries.filter((e) => e.control).length)),
				h("td", {}, s.secret ? t("editor.modes.secret_set") : t("editor.modes.secret_none")),
				h("td", {}, String(used)),
				h("td", {}, h("div", { class: "ed-actions" }, ...actions,
					button(t("editor.delete"), () => deleteSystem(api, s), { quiet: true, danger: true }))));
		});
		parts.push(h("div", { class: "table-wrap" }, h("table", { class: "data" },
			h("thead", {}, h("tr", {}, ...head.map((x) => h("th", {}, x)))), h("tbody", {}, ...rows))));
	}
	return h("div", {}, ...parts);
}

// Whether the tab is shown: a system type offered, or systems in the codeplug
export const systemsShown = (m, features) => offeredTypes(m, features).length > 0 || (m.systems ?? []).length > 0;

function newName(m, t) {
	const names = new Set((m.systems ?? []).map((s) => s.name));
	let i = (m.systems ?? []).length + 1;
	while (names.has(`${t("editor.modes.new_name")} ${i}`)) i++;
	return `${t("editor.modes.new_name")} ${i}`;
}

function deleteSystem(api, s) {
	const { t, model: m } = api;
	const used = m.channels.filter((c) => c.system === s).length;
	api.confirmDialog(t("editor.modes.delete_confirm", { name: s.name, n: used }), t("editor.delete"),
		() => api.change(t("editor.undo.delete"), () => remove(m, "systems", [s])));
}

// --- A system's header and its type's fields ---

export function systemDialog(api, s, isNew) {
	const { model: m, t } = api;
	const row = typeRow(s.type), mod = row.module;
	const holder = { get: (r) => r.fields, put: (r, key, v) => (r.fields = { ...r.fields, [key]: v }) };
	const specs = mod.fields();
	// The editor's own fields, by section; the type's fields follow them in each
	const own = {
		identity: [
			{ key: "name", label: t("editor.col.name"), type: "text", help: t("editor.modes.name_help"), parse: (r, k, v) => {
				v = String(v ?? "").trim();
				if (!v) return t("editor.err.no_name");
				if (v.length > MODE_LIMITS.name) return t("editor.err.too_long", { max: MODE_LIMITS.name });
				r.name = v;
			} },
		],
		radio: [
			// listen only is the user's per-system choice (7.1): never forced by sharing
			{ key: "transmit", label: t("editor.modes.transmit"), type: "select",
				options: () => [[0, t("editor.modes.tx0")], [1, t("editor.modes.tx1")], ...(mod.noRegField ? [[2, t("editor.modes.tx2")]] : [])],
				get: (r) => (!r.tx ? 0 : mod.noRegField && r.fields[mod.noRegField] ? 2 : 1),
				set: (r, v) => {
					r.tx = v > 0;
					if (mod.noRegField) r.fields = { ...r.fields, [mod.noRegField]: v === 2 };
				}, help: t(mod.noRegField ? "editor.modes.transmit_help_noreg" : "editor.modes.transmit_help") },
			{ key: "ownId", label: t("editor.modes.own_id"), type: "text", format: (v) => (v ? String(v) : ""), parse: (r, k, v) => {
				const res = parseSpec({ type: "int", min: 0, max: 0xFFFFFFFF }, v, t);
				if (res.error) return res.error;
				r.ownId = res.value;
			}, help: t("editor.modes.own_id_help"), disabled: (r) => !r.tx },
			mod.secret ? { key: "needsKey", label: t("editor.modes.needs_key"), type: "bool", help: t("editor.modes.needs_key_help") } : null,
		],
		fallback: [
			{ key: "fallback", label: t("editor.modes.fallback"), type: "select", options: (r) => fallbackOptions(m, t, r.fallback, null, t("editor.none")),
				help: t(mod.fallbackHelp ?? "editor.modes.fallback_help") },
		],
		sharing: [
			{ key: "sharing", label: t("editor.modes.share_what"), type: "select", options: () => SHARE_LEVELS.map((n) => [n, t(`editor.modes.share${n}`)]), help: t("editor.modes.sharing_help") },
		],
	};
	const sections = mod.sections ?? [{ id: "identity" }, { id: "radio" }, { id: "fallback" }, { id: "sharing" }];
	const fields = sections.flatMap((sec) => {
		const items = [...(own[sec.id] ?? []), ...specs.filter((x) => (x.section ?? "identity") === sec.id).map((x) => specField(x, t, holder, "sys"))].filter(Boolean);
		if (!items.length) return [];
		const enc = items.findIndex((x) => x.key === "sys.playEnc");
		if (enc >= 0) items.splice(enc + 1, 0, { type: "note", key: "sys.keys", text: () => p25KeysNote(m, t) });
		const intro = sec.intro ? [{ type: "note", key: `sys.intro.${sec.id}`, text: () => t(sec.intro) }] : [];
		return [{ group: t(`editor.modes.sec.${sec.id}`), ...(sec.advanced ? { collapsed: true } : {}) }, ...intro, ...items];
	});
	// the entry tables: control channels right after the identity, the optional ones (sites, plan) before sharing
	const tables = entryTables(api, s);
	const at = (id) => fields.findIndex((f) => f.group === t(`editor.modes.sec.${id}`));
	const ctl = tables.filter((x) => x.control), opt = tables.filter((x) => !x.control);
	const radio = at("radio");
	fields.splice(radio < 0 ? fields.length : radio, 0, ...ctl.flatMap((x) => x.fields));
	const share = at("sharing");
	fields.splice(share < 0 ? fields.length : share, 0, ...opt.flatMap((x) => x.fields));
	// the key, when the type has one: blank = none
	const sec = mod.secret;
	if (sec) {
		const keyHolder = { get: (r) => r.secret ?? sec.empty(), put: (r, key, v) => (r.secret = { ...(r.secret ?? sec.empty()), [key]: v }) };
		const share2 = at("sharing");
		fields.splice(share2 < 0 ? fields.length : share2, 0, { group: t("editor.modes.secret") },
			{ type: "note", key: "sys.keynote", text: () => t("editor.modes.secret_note") },
			...sec.fields.map((x) => ({ ...specField(x, t, keyHolder, "sec"), disabled: (r) => !r.needsKey })));
	}
	formDialog(t(isNew ? "editor.modes.add_title" : "editor.modes.edit_title", { name: s.name, type: t(`editor.mode_name.${row.token}`) }), fields, s, t, (work) => api.change(t("editor.undo.edit"), () => {
		if (isNew) {
			m.systems.push(s);
			assignNumbers(m.systems, MODE_LIMITS.systems);
		}
		const v = work.secret;
		Object.assign(s, work, { number: s.number });
		if (sec) s.secret = !v || Object.values(v).every((x) => x === "" || x === 0) ? null : v;
		syncModes(m);
	}), { list: true });
}

// --- A system's entries: a table per class, inside the system form ---

// Each class's part of the system form: { control, fields: [heading, help, the table] }. The rows are copies until the
// form saves; entries of classes the module doesn't edit are kept as they are.
function entryTables(api, s) {
	const { t, h, button } = api;
	const mod = typeRow(s.type).module;
	// a small button with a symbol: its name for the tooltip and screen readers
	const icon = (sym, name, fn, opts) => {
		const b = button(sym, fn, opts);
		b.title = name;
		b.setAttribute("aria-label", name);
		return b;
	};
	const others = s.entries.filter((e) => !mod.classes.some((c) => c.cls === e.cls));
	const work = [...mod.classes].sort((a, b) => !!b.control - !!a.control).map((c) => ({ c, rows: s.entries.filter((e) => e.cls === c.cls).map((e) => ({ ...e })) }));
	// a control channel table starts with one row to type into; left untouched, it isn't saved
	const fresh = (c, rows) => ({ cls: c.cls, group: 0xFF, flags: 0, control: false, ...c.newEntry(rows) });
	for (const w of work) if (w.c.control && !w.rows.length) w.rows.push({ ...fresh(w.c, w.rows), _blank: true });
	// a control channel's site goes last: the frequencies come first
	const columns = (c) => {
		const g = c.group ? [{ key: "group", label: c.groupLabel, type: "int", min: 0, max: c.groupMax }] : [];
		return c.control ? [...c.fields, ...g] : [...g, ...c.fields];
	};
	const parseAll = (form) => {
		const bad = [], out = [];
		for (const { c, rows } of work) {
			rows.forEach((r, i) => {
				if (r._blank && !r._text) return;
				const e = { ...r };
				delete e._blank;
				for (const col of columns(c)) {
					if (col.type === "bool" || col.type === "select") continue;
					const res = parseSpec(col, r._text?.[col.key] ?? formatSpec(col, r[col.key], t), t, e);
					if (res.error) bad.push(`${t(`editor.modes.class.${c.name}`)} ${i + 1}, ${label(t, col.label)}: ${res.error}`);
					else e[col.key] = res.value;
				}
				delete e._text;
				out.push(e);
			});
		}
		if (!bad.length) form.entries = [...out, ...others];
		return bad;
	};
	return work.map(({ c, rows }, n) => {
		const cols = columns(c);
		const tbody = h("tbody", {});
		const draw = () => {
			tbody.replaceChildren(...rows.map((r, i) => h("tr", {}, ...cols.map((col) => h("td", {}, cell(h, t, col, r))),
				h("td", {}, h("div", { class: "ed-actions" },
					c.control ? icon("↑", t("editor.modes.up"), () => {
						if (i) [rows[i - 1], rows[i]] = [rows[i], rows[i - 1]];
						draw();
					}, { quiet: true, disabled: !i }) : null,
					icon("−", t("editor.modes.remove_row"), () => {
						rows.splice(i, 1);
						draw();
					}, { quiet: true, danger: true }))))));
		};
		draw();
		const table = h("div", { class: "form-table" },
			h("div", { class: "table-wrap" }, h("table", { class: "data" },
				h("thead", {}, h("tr", {}, ...cols.map((x) => h("th", {}, label(t, x.label))), h("th", {}, ""))), tbody)),
			button(`+ ${t(`editor.modes.add_${c.name}`)}`, () => {
				rows.push(fresh(c, rows));
				draw();
			}, { quiet: true }));
		return {
			control: !!c.control,
			fields: [
				{ group: t(`editor.modes.class.${c.name}`), ...(c.control ? {} : { collapsed: !rows.length }) },
				{ type: "note", key: `sys.cls${c.cls}`, text: () => t(`editor.modes.class.${c.name}_help`) },
				// one parse covers every table: the first table's field does it
				{ type: "custom", key: `sys.tbl${c.cls}`, render: () => table, parse: (form) => (n === 0 ? parseAll(form) : []) },
			],
		};
	});
}

// One cell's input: a checkbox, a select, or text kept as typed until Save parses it
function cell(h, t, col, r) {
	if (col.type === "bool") {
		const box = h("input", { type: "checkbox", "aria-label": label(t, col.label) });
		box.checked = !!r[col.key];
		box.addEventListener("change", () => (r[col.key] = box.checked));
		return box;
	}
	if (col.type === "select") {
		const opts = col.options();
		const sel = h("select", { "aria-label": label(t, col.label) }, ...opts.map(([, l], i) => h("option", { value: String(i) }, label(t, l))));
		sel.selectedIndex = Math.max(0, opts.findIndex(([v]) => v === r[col.key]));
		sel.addEventListener("change", () => (r[col.key] = opts[sel.selectedIndex][0]));
		return sel;
	}
	const input = h("input", { type: "text", size: col.type === "freq" ? 9 : 5, spellcheck: "false", "aria-label": label(t, col.label), value: r._text?.[col.key] ?? formatSpec(col, r[col.key], t) });
	input.addEventListener("input", () => (r._text = { ...r._text, [col.key]: input.value }));
	return input;
}

// --- Radio tab: each offered kind's radio-wide record ---

export function modeSettingsPart(api, features) {
	const { model: m, t, h } = api;
	const out = [];
	for (const k of offeredKinds(m, features)) {
		const st = k.module.settings;
		if (!st) continue;
		const now = m.modeSettings?.[k.id] ?? st.decode(null);
		const rows = st.fields.map((spec) => {
			const id = `ms-${k.id}-${spec.key}`;
			const input = h("input", { type: "text", id, value: formatSpec(spec, now[spec.key] || null, t), spellcheck: "false" });
			const err = h("span", { class: "small ed-err" });
			input.addEventListener("change", () => {
				const res = parseSpec(spec, input.value, t, now);
				err.textContent = res.error ?? "";
				if (res.error) return;
				api.change(t("editor.undo.edit"), () => (m.modeSettings = { ...m.modeSettings, [k.id]: { ...(m.modeSettings?.[k.id] ?? now), [spec.key]: res.value } }));
			});
			return h("div", { class: "form-row" }, h("label", { for: id }, `${k.short}: ${label(t, spec.label)}`), input, spec.help ? h("span", { class: "small muted" }, t(spec.help)) : null, err);
		});
		out.push(...rows);
	}
	return out;
}

const DMR_KEY_PRIVACY = { 0x21: DMR_PRIV.enhanced, 0x24: DMR_PRIV.aes128, 0x25: DMR_PRIV.aes };

// The flag a P25 channel's parameters name a key's algorithm with (mode_p25.js), conventional (2) or trunked (3)
const P25_KEY_FLAG = { 0x84: "aes", 0x81: "des", 0xAA: "adp" };
let p25IdFormat = "hex";	// how the key list writes P25 key IDs: "hex" or "decimal"

// Several DMR ARC4 keys in one change, as lyra XE1POC's editor does: rows of {original, id, key} as typed, original null
// for a new one; an existing key's empty key field keeps it. The channels that use a renumbered key follow. The error,
// or undefined
const arc4 = KEY_ALGS.find((a) => a.token === "arc4");
export function applyArc4Keys(m, rows, t) {
	const ring = m.keyring ?? [];
	const changed = new Map(), added = [];
	for (const { original, id, key } of rows) {
		const typedId = id.trim(), typed = key.trim().replace(/[\s:-]/g, "").toUpperCase();
		if (!original && !typedId && !typed) continue;
		const n = Number(typedId);
		if (!/^\d+$/.test(typedId) || n < arc4.idMin || n > arc4.idMax) return t("editor.err.range", { min: arc4.idMin, max: arc4.idMax });
		const hex = typed || original?.key || "";
		if (!validKeyHex(arc4.alg, hex)) return t("editor.keys.bad", { n: 2 * keyBytes(arc4.alg) });
		if (original) changed.set(original, { ...original, id: n, key: hex });
		else added.push({ ...newKey(arc4.alg), id: n, key: hex });
	}
	const next = [...ring.map((k) => changed.get(k) ?? k), ...added];
	if (next.length > KEY_MAX) return t("editor.err.range", { min: 0, max: KEY_MAX });
	const ids = next.filter((k) => k.alg === arc4.alg).map((k) => k.id);
	if (new Set(ids).size !== ids.length) return t("editor.keys.bulk_arc4_duplicate");
	// from the IDs as they were, all at once: two keys may trade theirs. An ID two keys shared says nothing
	const before = ring.filter((k) => k.alg === arc4.alg).map((k) => k.id);
	const moved = new Map([...changed].filter(([k]) => before.filter((x) => x === k.id).length === 1).map(([k, now]) => [k.id, now.id]));
	m.keyring = next;
	for (const ch of m.channels) {
		if (ch.mode === "dmr" && !ch.kind && ch.dmrPrivacy === DMR_PRIV.enhanced && moved.has(ch.dmrPrivacyKey)) ch.dmrPrivacyKey = moved.get(ch.dmrPrivacyKey);
	}
}

function arc4Dialog(api) {
	const { h, t, button, model: m } = api;
	const rows = [];
	const list = h("div", { class: "form-grid form-list" });
	const err = h("p", { class: "ed-err", "aria-live": "polite" });
	const add = (original = null) => {
		const i = rows.length;
		const id = h("input", { type: "text", id: `arc4-id-${i}`, inputmode: "numeric", size: "6", value: String(original?.id ?? ""), autocomplete: "off" });
		const key = h("input", { type: "password", id: `arc4-key-${i}`, size: "12", autocomplete: "off", spellcheck: "false", placeholder: original ? "••••••••••" : "" });
		rows.push({ original, id, key });
		list.append(h("div", { class: "form-row" }, h("label", { for: id.id }, t("editor.keys.id")), id, h("label", { for: key.id }, t("editor.keys.key")), key));
		return id;
	};
	for (const k of m.keyring ?? []) if (k.alg === arc4.alg) add(k);
	if (!rows.length) add();
	const more = button(t("editor.keys.add"), () => {
		add().focus();
		more.disabled = rows.length >= arc4.idMax;
	}, { disabled: rows.length >= arc4.idMax });
	api.dialog(t("editor.keys.bulk_arc4"), [h("p", {}, t("editor.keys.bulk_arc4_help")), list, more, err], t("editor.apply"), (close) => {
		let bad;
		api.change(t("editor.undo.edit"), () => {
			bad = applyArc4Keys(m, rows.map(({ original, id, key }) => ({ original, id: id.value, key: key.value })), t);
			if (bad) return false;
		});
		if (bad) err.textContent = bad;
		else close();
	}, () => rows.forEach(({ key }) => (key.value = "")));
}

// The keyring (docs/spec/air-encryption.md 4) in the Radio tab: traffic keys of the air modes the radio runs, or the
// codeplug holds. A channel names a key by its algorithm and key id; the key itself never goes in a shared zone and
// is left out of exported codeplugs. Each key is a row: its ID, masked key and delete.
export function keyringPart(api, features) {
	const { model: m, t, h, button } = api;
	const ring = m.keyring ?? [];
	const offered = offeredKinds(m, features).map((k) => k.token);
	const have = Array.isArray(features) ? features : String(features ?? "").split(",");
	const algs = KEY_ALGS.filter((a) => offered.includes(a.token.toUpperCase()) || (a.feature && have.includes(a.feature)) ||
		((a.token === "dmr" || a.token === "dmr128" || a.token === "arc4") && (have.includes("DMR") || m.channels.some((c) => c.mode === "dmr" && !c.kind))));
	if (!algs.length && !ring.length) return [];
	const set = (k, patch) => api.change(t("editor.undo.edit"), () => (m.keyring = (m.keyring ?? []).map((x) => (x === k ? { ...x, ...patch } : x))));
	const reformat = [];	// each P25 ID field written again when the format is changed
	const rows = ring.map((k, i) => {
		const a = keyAlg(k.alg);
		const hexId = () => a.hex && p25IdFormat === "hex";
		const idText = (n) => hexId() ? n.toString(16).toUpperCase().padStart(4, "0") : String(n);
		const id = h("input", { type: "text", id: `kr-id-${i}`, value: idText(k.id), size: "6", spellcheck: "false" });
		const hexLength = 2 * keyBytes(k.alg);
		const keyLength = a.decimalSeed ? 5 : hexLength;
		const shownKey = a.decimalSeed && k.key ? String(scramblerSeed(k.key)) : k.key;
		const key = h("input", { type: "password", id: `kr-key-${i}`,
			value: shownKey, size: String(keyLength + 2),
			inputmode: a.decimalSeed ? "numeric" : "text", spellcheck: "false", autocomplete: "off" });
		const err = h("span", { class: "small ed-err", "aria-live": "polite" });
		if (a.hex) reformat.push(() => {
			id.value = idText(k.id);
			err.textContent = "";
		});
		id.addEventListener("change", () => {
			const value = id.value.trim();
			const n = hexId() ? parseInt(value, 16) : Number(value);
			const digits = hexId() ? /^(0x)?[0-9a-f]+$/i : /^[0-9]+$/;
			if (!digits.test(value) || n < (a.idMin ?? 0) || n > a.idMax) {
				id.value = idText(k.id);
				err.textContent = t("editor.err.range", { min: idText(a.idMin ?? 0), max: idText(a.idMax) });
				return;
			}
			id.value = idText(n);
			if (n === k.id) {
				err.textContent = "";
				return;
			}
			if (ring.some((other) => other !== k && other.alg === k.alg && other.id === n)) {
				id.value = idText(k.id);
				err.textContent = t("editor.problem.key_duplicate");
				return;
			}
			err.textContent = "";
			const privacy = DMR_KEY_PRIVACY[k.alg];
			api.change(t("editor.undo.edit"), () => {
				m.keyring = m.keyring.map((other) => other === k ? { ...k, id: n } : other);
				if (!validKeyHex(k.alg, k.key)) return;
				// The channels that use it follow; not when another key holds the old ID too: whose they are isn't known
				const p25 = P25_KEY_FLAG[k.alg];
				if ((k.alg === SCRAMBLER_ALG || p25) && !ring.some((other) => other !== k && other.alg === k.alg && other.id === k.id)) {
					for (const ch of m.channels) {
						const uses = p25 ? (ch.kind === 2 || ch.kind === 3) && ch.params?.[p25] : ch.kind === SCRAMBLER_KIND;
						if (uses && ch.params?.keyId === k.id) ch.params = { ...ch.params, keyId: n };
					}
				}
				if (privacy === undefined) return;
				for (const ch of m.channels) {
					const currentPrivacy = ch.dmrPrivacy ?? (ch.dmrAesKid ? DMR_PRIV.aes : DMR_PRIV.default);
					if (ch.mode === "dmr" && !ch.kind && currentPrivacy === privacy &&
						(ch.dmrPrivacyKey ?? ch.dmrAesKid) === k.id) {
						ch.dmrPrivacy = privacy;
						ch.dmrPrivacyKey = n;
					}
				}
			});
		});
		const keyChars = a.decimalSeed ? /^[0-9]+$/ : /^[0-9A-Fa-f\s:-]+$/;
		const badKey = () => t(a.decimalSeed ? "editor.keys.bad_seed" : "editor.keys.bad", { n: hexLength });
		const validDraft = (value) => (!value || keyChars.test(value)) &&
			(a.decimalSeed ? value : value.replace(/[\s:-]/g, "")).length <= keyLength;
		let lastDraft = shownKey;
		key.addEventListener("beforeinput", (event) => {
			if (event.isComposing || event.data == null) return;
			const start = key.selectionStart ?? key.value.length;
			const end = key.selectionEnd ?? start;
			const candidate = key.value.slice(0, start) + event.data + key.value.slice(end);
			if (!validDraft(candidate)) {
				event.preventDefault();
				err.textContent = badKey();
			}
		});
		// Some paste, autofill and IME events have no beforeinput data.
		key.addEventListener("input", (event) => {
			if (event?.isComposing) return;
			if (!validDraft(key.value)) {
				key.value = lastDraft;
				err.textContent = badKey();
				return;
			}
			lastDraft = key.value;
			err.textContent = "";
		});
		key.addEventListener("compositionend", () => {
			if (!validDraft(key.value)) {
				key.value = lastDraft;
				err.textContent = badKey();
			} else {
				lastDraft = key.value;
				err.textContent = "";
			}
		});
		key.addEventListener("change", () => {
			const value = key.value.trim();
			const normalized = a.decimalSeed ? (keyChars.test(value) ? scramblerKeyHex(Number(value)) : "") :
				value.replace(/[\s:-]/g, "").toUpperCase();
			if (!validKeyHex(k.alg, normalized)) {
				key.value = lastDraft = shownKey;
				err.textContent = badKey();
				return;
			}
			err.textContent = "";
			set(k, { key: normalized });
		});
		return h("div", { class: "form-row" }, h("label", { for: `kr-id-${i}` }, t(`editor.keys.alg.${a.token}`) + " " + t("editor.keys.id")), id,
			h("label", { for: `kr-key-${i}` }, t("editor.keys.key")), key,
			button(t("editor.delete"), () => api.change(t("editor.undo.delete"), () => (m.keyring = (m.keyring ?? []).filter((x) => x !== k))), { quiet: true, danger: true }), err);
	});
	const pick = h("select", { "aria-label": t("editor.keys.title") }, ...KEY_ALGS.filter((a) => !a.feature || features == null || have.includes(a.feature)).map((a) => h("option", { value: String(a.alg) }, t(`editor.keys.alg.${a.token}`))));
	const format = h("select", { id: "kr-p25-format" }, ...["hex", "decimal"].map((x) => h("option", { value: x, selected: x === p25IdFormat }, t(`editor.keys.id_${x}`))));
	format.addEventListener("change", () => {
		p25IdFormat = format.value;
		reformat.forEach((f) => f());
	});
	return [
		h("h3", {}, t("editor.keys.title")),
		h("p", { class: "small muted" }, t("editor.keys.intro")),
		h("p", { class: "small muted" }, t("editor.keys.basic_note")),
		...(reformat.length ? [h("div", { class: "form-row" }, h("label", { for: "kr-p25-format" }, t("editor.keys.p25_id_format")), format)] : []),
		...rows,
		h("div", { class: "ed-actions" }, pick, button(t("editor.keys.add"), () => api.change(t("editor.undo.add"), () => (m.keyring = [...(m.keyring ?? []), newKey(Number(pick.value))])), { disabled: ring.length >= KEY_MAX }),
			...(algs.includes(arc4) || ring.some((k) => k.alg === arc4.alg) ? [button(t("editor.keys.bulk_arc4"), () => arc4Dialog(api))] : [])),
	];
}

export { SYSTEM_TYPES };
