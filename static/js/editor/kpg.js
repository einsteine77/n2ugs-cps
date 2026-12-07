// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 7): the KPG-style screens of the Codeplug Editor.
//   System/Personality: the System List; the selected system's General (name, protocol, shared TOT and squelch) and
//     its Personality List. A personality is a channel record of the system; Edit opens the channel dialog. A trunked
//     system (P25, DMR Tier III) adds Trunking (control channels, listen only, the full settings in the Systems tab's
//     dialog) and lists talkgroups: each a personality of the trunked kind calling one group contact, or every call.
//   Zone/Channel: the Zone List, the selected zone's Channel List, and for the selected entry Personality Assignment
//     (System, Personality), Personality Information (read only) and Channel Information (Channel Name, Scan Add).
//     An entry that differs from its personality (its own name or Scan Add) is a linked copy (codeplug/kpg.js).
// ctx: { model, t, h, button, change, openChannel }

import { contactListEdit } from "./talkgroups.js?v=7502a36d0b";
import { newChannel, newContact, remove, numberAll } from "../codeplug/model.js?v=f405e33757";
import { setKind, newSystem, syncModes } from "../codeplug/channelmodes.js?v=58695942f3";
import { typeRow } from "../codeplug/modes.js?v=e524962997";
import { LIMITS } from "../codeplug/records.js?v=5d4a4375fc";
import { PROTOS, TRUNK, LINKED, SYSTEMS_MAX, followPersonality, fits, protoFor } from "../codeplug/kpg.js?v=21fd6e70f2";
import { systemDialog } from "./modesview.js?v=62d7e04b99";
import { powerOptions } from "./views.js?v=bf0b25f1d4";
import { openRrImport } from "./rrpart.js?v=5ce816562e";

const KIND = { nxdn: 4, p25: 2, p25t: 3, dmrt: 1 };
const LETTER = { fm: "A", dmr: "D", nxdn: "N", p25: "P", p25t: "PT", dmrt: "DT", mixed: "M" };
const SHORT = { fm: "FM", dmr: "DMR", nxdn: "NXDN", p25: "P25", p25t: "P25 TRK", dmrt: "DMR TRK", mixed: "MIXED" };
// The highest talkgroup a trunked protocol calls
const TG_MAX = { p25t: 0xFFFF, dmrt: 0xFFFFFF };
const sel = { sys: 0, per: null, zone: 0, entry: 0 };

const personalities = (m, i) => m.channels.filter((c) => c.w2sys === i && !c.w2link);
const mhz = (hz) => (hz ? (hz / 1e6).toFixed(6) : "");
const protoOf = (c) => (c.kind === 4 ? "nxdn" : c.kind === 2 ? "p25" : c.kind === 3 ? "p25t" : c.kind === 1 ? "dmrt" : c.mode);
// Transmit allowed: a channel of a kind keeps it in its tag (its record is the receive-only stand-in)
const txOk = (c) => (c.kind ? !!c.tagTx : !c.rxOnly);
const powerText = (t, c) => powerOptions(t).find(([n]) => n === c.power)?.[1] ?? String(c.power);
// Channel spacing as the channel form shows it: NXDN's from its rate, P25 always 12.5
function spacingText(c) {
	if (c.kind === 4) return c.params?.rate9600 === false ? "6.25 (NXDN 4800)" : "12.5 (NXDN 9600)";
	if (c.kind === 2) return "12.5";
	return (c.bw ?? 12.5) === 25 ? "25 (Wide)" : "12.5 (Narrow)";
}
const hex3 = (v) => (v ?? 0).toString(16).toUpperCase().padStart(3, "0");
const tgOf = (c) => (c.contact && typeof c.contact === "object" ? c.contact : null);
// A trunked system's system, when it is still in the codeplug
const trunkOf = (m, s) => (LINKED[s?.proto] && s.trunk && s.trunk.type === LINKED[s.proto].type && (m.systems ?? []).includes(s.trunk) ? s.trunk : null);

// "Ch n" ("TG n"), the lowest n no channel's name has: names stay unique (the Problems tab warns on duplicates)
function freeName(m, stem = "Ch") {
	const names = new Set(m.channels.map((c) => c.name));
	let n = 1;
	while (names.has(`${stem} ${n}`)) n++;
	return `${stem} ${n}`;
}

// The system's trunked system, made when it has none (named as the system)
function ensureTrunk(m, s) {
	const have = trunkOf(m, s);
	if (have || !TRUNK[s.proto]) return have;
	m.systems ??= [];
	const x = newSystem(m, TRUNK[s.proto].type, s.name.slice(0, 16));
	m.systems.push(x);
	numberAll(m);
	s.trunk = x;
	return x;
}

// A trunked system no channel uses any more goes with the system that made it
function dropTrunk(m, x) {
	if (x && !m.channels.some((c) => c.system === x)) remove(m, "systems", [x]);
}

// Channel c made the protocol's first mode (a system's channel that doesn't fit it)
function makeProto(m, c, proto, s) {
	if (KIND[proto]) {
		setKind(m, c, KIND[proto]);
		c.tagTx = true;		// a personality talks unless it is made receive only (a trunked one: unless the system listens only)
		if (TRUNK[proto]) c.system = trunkOf(m, s);
		else c.rxOnly = false;
	} else setKind(m, c, 0, proto === "mixed" ? "fm" : proto);	// a mixed system's first mode: analog
}

// The system index for a channel of this protocol: the selected one when it fits, else the first of the protocol, else a
// new one (with its trunked system for a trunked channel)
function homeFor(m, c, prefer) {
	const sys = m.w2systems;
	if (sys[prefer] && fits(sys[prefer], c)) return prefer;
	const proto = protoFor(c);
	let i = sys.findIndex((x) => x.proto === proto);
	if (i < 0) {
		if (sys.length >= SYSTEMS_MAX) return -1;
		let n = 1;
		const stem = SHORT[proto] ?? proto.toUpperCase();
		while (sys.some((x) => x.name === `${stem} ${n}`)) n++;
		sys.push({ name: `${stem} ${n}`, proto, squelch: null, tot: null, bw: null, rxList: null, ...(TRUNK[proto] ? { trunk: c.system && typeof c.system === "object" ? c.system : null } : {}) });
		i = sys.length - 1;
	}
	return i;
}

// Channels into systems that fit them; their linked copies follow
function placeAll(m, list, prefer) {
	for (const c of list) {
		const i = homeFor(m, c, prefer);
		if (i < 0) continue;
		c.w2sys = i;
		for (const x of m.channels) if (x.w2link === c) x.w2sys = i;
	}
}

// The group contact with this ID, made when there is none
function groupContact(m, id, name) {
	let g = m.contacts.find((x) => x.type === "group" && x.id === id);
	if (!g) {
		if (m.contacts.length >= LIMITS.contacts) return null;
		g = newContact({ name: (name || `TG ${id}`).slice(0, 16), id, type: "group" });
		m.contacts.push(g);
		numberAll(m);
	}
	return g;
}

// A list table: rows [cells], the selected index, onPick(i), onOpen(i) on a double click
function listTable(h, heads, rows, at, onPick, onOpen) {
	return h("table", { class: "w2-list" },
		h("thead", {}, h("tr", {}, ...heads.map((x) => h("th", {}, x)))),
		h("tbody", {}, ...rows.map((cells, i) => {
			const tr = h("tr", { class: i === at ? "w2-sel" : "", tabindex: "0" }, ...cells.map((x) => h("td", {}, x)));
			tr.addEventListener("click", () => onPick(i));
			tr.addEventListener("keydown", (e) => { if (e.key === "Enter") onOpen?.(i); });
			if (onOpen) tr.addEventListener("dblclick", () => onOpen(i));
			return tr;
		})));
}

// --- System/Personality ---

export function personalityTab(ctx) {
	const { model: m, t, h, button, change } = ctx;
	m.w2systems ??= [];
	const sys = m.w2systems;
	if (sel.sys >= sys.length) sel.sys = Math.max(0, sys.length - 1);
	const s = sys[sel.sys];
	const unassigned = m.channels.filter((c) => !(c.w2sys >= 0 && c.w2sys < sys.length) && !c.w2link);
	const redraw = () => ctx.refresh();
	const edit = (label, fn) => change(t(label || "editor.undo.edit"), fn);

	const addSystem = () => edit("editor.undo.edit", () => {
		if (sys.length >= SYSTEMS_MAX) return false;
		sys.push({ name: `System ${sys.length + 1}`, proto: "dmr", squelch: null, tot: null, bw: null });
		sel.sys = sys.length - 1;
	});
	const delSystem = () => {
		if (!s) return;
		const n = personalities(m, sel.sys).length;
		if (n && !confirm(t("editor.w2k.del_system", { name: s.name, n }))) return;
		edit(null, () => {
			const gone = personalities(m, sel.sys);
			const copies = m.channels.filter((c) => c.w2link && gone.includes(c.w2link));
			remove(m, "channels", [...gone, ...copies]);
			dropTrunk(m, trunkOf(m, s));
			sys.splice(sel.sys, 1);
			for (const c of m.channels) if (c.w2sys > sel.sys) c.w2sys--;
		});
	};
	const moveSystem = (d) => {
		const j = sel.sys + d;
		if (!s || j < 0 || j >= sys.length) return;
		edit(null, () => {
			[sys[sel.sys], sys[j]] = [sys[j], sys[sel.sys]];
			for (const c of m.channels) c.w2sys = c.w2sys === sel.sys ? j : c.w2sys === j ? sel.sys : c.w2sys;
			sel.sys = j;
		});
	};

	const left = h("div", { class: "w2-col w2-narrow" },
		h("h3", {}, t("editor.w2k.system_list")),
		listTable(h, [t("editor.w2k.no"), "", t("editor.w2k.system_name")],
			sys.map((x, i) => [String(i + 1), LETTER[x.proto] || "?", x.name]), sel.sys, (i) => { sel.sys = i; sel.per = null; redraw(); }),
		h("div", { class: "w2-btns" }, button(t("editor.w2k.add"), addSystem), button(t("editor.w2k.delete"), delSystem, { disabled: !s }),
			button("↑", () => moveSystem(-1), { disabled: !s }), button("↓", () => moveSystem(1), { disabled: !s }),
			button(t("editor.rr.button"), () => openRrImport(ctx.api), { quiet: true })),
		unassigned.length ? h("div", { class: "w2-note" }, h("p", { class: "small" }, t("editor.w2k.unassigned", { n: unassigned.length })),
			button(t(s ? "editor.w2k.adopt" : "editor.w2k.adopt_new", { name: s?.name }), () => edit(null, () => placeAll(m, unassigned, sel.sys)), { quiet: true })) : null);

	if (!s) {
		return h("div", { class: "w2-kpg" }, left, h("div", { class: "w2-col" }, h("p", { class: "muted" }, t("editor.w2k.no_systems"))));
	}

	// General
	const nameIn = h("input", { type: "text", value: s.name, maxlength: 16 });
	nameIn.addEventListener("change", () => edit(null, () => {
		const was = s.name;
		s.name = nameIn.value.trim() || s.name;
		const tr = trunkOf(m, s);
		if (tr && tr.name === was) tr.name = s.name.slice(0, 16);
	}));
	const protoSel = h("select", {}, ...PROTOS.map((p) => h("option", { value: p }, t("editor.w2k.proto_" + p))));
	protoSel.value = s.proto;
	protoSel.addEventListener("change", () => {
		// the channels that don't fit the new protocol become its first mode
		const list = personalities(m, sel.sys).filter((c) => !fits({ proto: protoSel.value }, c));
		if (list.length && !confirm(t("editor.w2k.proto_change", { n: list.length, proto: t("editor.w2k.proto_" + protoSel.value) }))) {
			protoSel.value = s.proto;
			return;
		}
		edit(null, () => {
			const old = trunkOf(m, s);
			s.proto = protoSel.value;
			if (old && old.type !== LINKED[s.proto]?.type) s.trunk = null;
			ensureTrunk(m, s);
			for (const c of list) makeProto(m, c, s.proto, s);
			if (old && s.trunk !== old) dropTrunk(m, old);
			syncModes(m);
		});
	});
	const totIn = h("input", { type: "text", value: s.tot ?? "", placeholder: t("editor.w2k.per_personality"), maxlength: 4 });
	totIn.addEventListener("change", () => {
		const v = totIn.value.trim();
		const n = Number(v);
		if (v !== "" && !(Number.isInteger(n) && n >= 0 && n <= 495)) return void (totIn.value = s.tot ?? "");
		edit(null, () => { s.tot = v === "" ? null : n; });
	});
	const sqSel = h("select", {}, h("option", { value: "" }, t("editor.w2k.per_personality")),
		...Array.from({ length: 10 }, (_, i) => h("option", { value: String(i) }, String(i))));
	sqSel.value = s.squelch == null ? "" : String(s.squelch);
	sqSel.addEventListener("change", () => edit(null, () => { s.squelch = sqSel.value === "" ? null : Number(sqSel.value); }));
	const row = (label, el) => h("div", { class: "form-row" }, h("label", {}, label), el);
	// Analog bandwidth (Kenwood Wide/Narrow) for every analog channel of the system: hams run Wide, Part 90 Narrow
	let bwSel = null;
	{	// every system takes analog channels, a trunked one too
		bwSel = h("select", {}, h("option", { value: "" }, t("editor.w2k.per_personality")),
			h("option", { value: "12.5" }, t("editor.w2k.bw_narrow")), h("option", { value: "25" }, t("editor.w2k.bw_wide")));
		bwSel.value = s.bw == null ? "" : String(s.bw);
		bwSel.addEventListener("change", () => edit(null, () => {
			s.bw = bwSel.value === "" ? null : Number(bwSel.value);
			if (s.bw != null) for (const c of m.channels) if (c.w2sys === sel.sys && !c.kind && c.mode === "fm") c.bw = s.bw;
		}));
	}
	// Group ID Scan: an RX group list every digital channel of the system hears (Kenwood Group ID Scan, Motorola Receive
	// Group List). "new": a list made of the talkgroups the system's channels call
	const conv = ["dmr", "p25", "mixed"].includes(s.proto);	// NXDN: Group IDs below (a mixed system's NXDN channels: their own)
	let gidSel = null;
	if (conv) {
		if (s.rxList && !m.rxLists.includes(s.rxList)) s.rxList = null;
		gidSel = h("select", {}, h("option", { value: "" }, t("editor.w2k.per_personality")),
			...m.rxLists.map((l, i) => h("option", { value: String(i) }, l.name)),
			h("option", { value: "new" }, t("editor.w2k.gid_new")));
		gidSel.value = s.rxList ? String(m.rxLists.indexOf(s.rxList)) : "";
		gidSel.addEventListener("change", () => edit(null, () => {
			const v = gidSel.value;
			if (v === "new") {
				if (m.rxLists.length >= LIMITS.rxLists) return false;
				const groups = [...new Set(personalities(m, sel.sys).map(tgOf).filter((g) => g && g.type === "group"))].slice(0, LIMITS.rxListContacts);
				const l = { number: null, name: s.name.slice(0, 16), contacts: groups };
				m.rxLists.push(l);
				numberAll(m);
				s.rxList = l;
			} else s.rxList = v === "" ? null : m.rxLists[Number(v)];
		}));
	}
	// NXDN: the radio ID this system's channels send (a channel-mode NXDN system's own ID, made when first set)
	let nxIdIn = null;
	if (s.proto === "nxdn") {
		const nx = trunkOf(m, s);
		nxIdIn = h("input", { type: "text", value: nx?.ownId || "", placeholder: t("editor.w2k.nxdn_id_radio"), maxlength: 5, inputmode: "numeric" });
		nxIdIn.addEventListener("change", () => {
			const v = nxIdIn.value.trim(), n = Number(v);
			if (v !== "" && !(Number.isInteger(n) && n >= 1 && n <= 65519)) return void (nxIdIn.value = nx?.ownId || "");
			edit(null, () => {
				let x = trunkOf(m, s);
				if (!x && v === "") return false;
				if (!x) {
					x = newSystem(m, 4, s.name.slice(0, 16));
					m.systems.push(x);
					numberAll(m);
					s.trunk = x;
				}
				x.ownId = v === "" ? 0 : n;
				for (const c of personalities(m, sel.sys)) if (c.kind === 4) c.system = x;
			});
		});
	}
	// NXDN: Group IDs on or off for every channel of the system (off: PTT calls group 0 and the group line is hidden,
	// as a Kenwood without Group IDs)
	let useGid = null;
	if (s.proto === "nxdn") {
		const mine = personalities(m, sel.sys).filter((c) => c.kind === 4);
		useGid = h("input", { type: "checkbox", id: "w2-usegid" });
		useGid.checked = mine.length ? mine.some((c) => !c.params?.noGroup) : false;
		useGid.addEventListener("change", () => edit(null, () => {
			for (const c of m.channels) {
				if (c.w2sys !== sel.sys || c.kind !== 4) continue;
				c.params = { ...(c.params ?? {}), noGroup: !useGid.checked };
				c.hideTg = !useGid.checked;
				if (!useGid.checked) c.rxList = null;
			}
		}));
	}
	// NXDN: the transmit frame type for every channel of the system (w2wfp.md 12); mixed when they differ
	let frameSel = null;
	if (s.proto === "nxdn") {
		const mine = personalities(m, sel.sys).filter((c) => c.kind === 4);
		const on = mine.filter((c) => c.params?.rtch).length;
		frameSel = h("select", {}, h("option", { value: "0" }, t("editor.nxdn.frame_rdch")), h("option", { value: "1" }, t("editor.nxdn.frame_rtch")),
			on && on < mine.length ? h("option", { value: "mixed" }, t("editor.w2k.mixed")) : null);
		frameSel.value = on && on < mine.length ? "mixed" : on ? "1" : "0";
		frameSel.addEventListener("change", () => {
			if (frameSel.value === "mixed") return;
			edit(null, () => {
				for (const c of m.channels) if (c.w2sys === sel.sys && c.kind === 4) c.params = { ...(c.params ?? {}), rtch: frameSel.value === "1" };
			});
		});
	}
	// Simple mode's talkgroup / group ID line for every channel of the system at once (each channel keeps the setting)
	let showTg = null;
	if (["dmr", "nxdn", "p25", "p25t", "dmrt", "mixed"].includes(s.proto)) {
		const mine = personalities(m, sel.sys);
		showTg = h("input", { type: "checkbox", id: "w2-showtg" });
		showTg.checked = mine.length ? mine.some((c) => !c.hideTg) : s.proto !== "nxdn";
		showTg.addEventListener("change", () => edit(null, () => {
			for (const c of m.channels) if (c.w2sys === sel.sys) c.hideTg = !showTg.checked;
		}));
	}
	const general = h("div", { class: "w2-box" }, h("h4", {}, t("editor.w2k.general")),
		h("div", { class: "form-grid" }, row(t("editor.w2k.system_name"), nameIn), row(t("editor.w2k.protocol"), protoSel),
			row(t("editor.w2k.tot"), totIn), row(t("editor.w2k.squelch"), sqSel),
			bwSel ? row(t("editor.w2k.bw"), bwSel) : null, gidSel ? row(t("editor.w2k.gid"), gidSel) : null,
			nxIdIn ? row(t("editor.w2k.nxdn_id"), nxIdIn) : null,
			useGid ? h("div", { class: "form-row" }, h("label", { for: "w2-usegid" }, useGid, " ", t("editor.w2k.use_gid"))) : null,
			frameSel ? row(t("editor.nxdn.frame_type"), frameSel) : null,
			showTg ? h("div", { class: "form-row" }, h("label", { for: "w2-showtg" }, showTg, " ", t(s.proto === "nxdn" ? "editor.w2k.show_gid" : "editor.w2k.show_tg"))) : null),
		nxIdIn ? h("p", { class: "small muted" }, t("editor.w2k.nxdn_id_help")) : null,
		h("p", { class: "small muted" }, t("editor.w2k.shared_help")),
		gidSel ? h("p", { class: "small muted" }, t(s.proto === "dmr" ? "editor.w2k.gid_help_dmr" : "editor.w2k.gid_help")) : null);
	const trunking = TRUNK[s.proto] ? trunkBox(ctx, s, edit) : null;

	// Personality List
	const list = personalities(m, sel.sys);
	let at = list.indexOf(sel.per);
	if (at < 0 && list.length) {
		at = 0;
		sel.per = list[0];
	}
	const per = list[at];
	const addPer = (copyOf) => edit(null, () => {
		if (m.channels.length >= LIMITS.channels) return false;
		const c = copyOf ? { ...copyOf, number: null, name: `${copyOf.name} 2`.slice(0, 16), w2link: null }
			: newChannel({ name: freeName(m, TRUNK[s.proto] ? "TG" : "Per"), w2sys: sel.sys, w2link: null });
		if (copyOf?.params) c.params = structuredClone(copyOf.params);
		if (!copyOf) {
			ensureTrunk(m, s);
			makeProto(m, c, s.proto, s);
			const mates = personalities(m, sel.sys);
			c.hideTg = mates.length ? mates.every((x) => x.hideTg) : s.proto === "nxdn";
			if (s.proto === "nxdn" && trunkOf(m, s)) c.system = trunkOf(m, s);
			// a new NXDN channel follows its system's Group IDs setting: off unless a channel of it has them
			if (c.kind === 4) c.params = { ...(c.params ?? {}), noGroup: !mates.some((x) => x.kind === 4 && !x.params?.noGroup) };
			if (TRUNK[s.proto]) c.params = { ...(c.params ?? {}), followAll: true };	// a new talkgroup scans the system until given its ID
		}
		c.w2sys = sel.sys;
		m.channels.push(c);
		numberAll(m);
		sel.per = c;
	});
	const delPer = () => per && edit(null, () => {
		remove(m, "channels", [per, ...m.channels.filter((c) => c.w2link === per)]);
		sel.per = null;
	});
	const movePer = (d) => {
		const other = list[at + d];
		if (!per || !other) return;
		edit(null, () => {
			const i = m.channels.indexOf(per), j = m.channels.indexOf(other);
			[m.channels[i], m.channels[j]] = [m.channels[j], m.channels[i]];
			if (per.number && other.number) [per.number, other.number] = [other.number, per.number];
		});
	};
	const trunked = !!TRUNK[s.proto];
	const heads = trunked
		? [t("editor.w2k.no"), t("editor.w2k.tg_name"), t("editor.w2k.tg_col"), t("editor.w2k.type")]
		: [t("editor.w2k.no"), t("editor.w2k.personality_name"), t("editor.w2k.rx"), t("editor.w2k.tx"), t("editor.w2k.type")];
	// a trunked system's analog channels: their frequency where a talk group shows its group
	const isTg = (c) => trunked && c.kind === TRUNK[s.proto].kind;
	const cells = (c, i) => trunked
		? [String(i + 1), c.name, isTg(c) ? tgText(t, c) : mhz(c.rxHz), SHORT[protoOf(c)] ?? "?"]
		: [String(i + 1), c.name, mhz(c.rxHz), txOk(c) ? mhz(c.txHz) : "—", (SHORT[protoOf(c)] ?? (protoOf(c) || "").toUpperCase()) + (fits(s, c) ? "" : "  ⚠")];
	const misfits = list.filter((c) => !fits(s, c));
	const pers = h("div", { class: "w2-box" }, h("h4", {}, t(trunked ? "editor.w2k.tg_list" : "editor.w2k.personality_list"),
		h("span", { class: "small muted" }, `  ${t("editor.w2k.total")} ${list.length}`)),
		listTable(h, heads, list.map(cells), at, (i) => { sel.per = list[i]; redraw(); }, (i) => ctx.openChannel(list[i])),
		h("div", { class: "w2-btns" }, button(t("editor.w2k.add"), () => addPer(null)), button(t("editor.w2k.copy"), () => addPer(per), { disabled: !per }),
			button(t("editor.w2k.delete"), delPer, { disabled: !per }), button("↑", () => movePer(-1), { disabled: !per }),
			button("↓", () => movePer(1), { disabled: !per }), button(t("editor.w2k.edit"), () => ctx.openChannel(per), { disabled: !per, primary: true })),
		misfits.length ? h("div", { class: "w2-note" }, h("p", { class: "small" }, t("editor.w2k.misfits", { n: misfits.length, proto: t("editor.w2k.proto_" + s.proto) })),
			button(t("editor.w2k.misfits_move"), () => edit(null, () => placeAll(m, misfits, -1)), { quiet: true })) : null,
		per && isTg(per) ? talkgroupEdit(ctx, s, per, edit) : null,
		per ? h("div", { class: "w2-box" }, h("h4", {}, t("editor.w2c.clist_title"), h("span", { class: "small muted" }, `  ${per.name}`)), contactListEdit(ctx, per, edit)) : null,
		h("p", { class: "small muted" }, t(trunked ? "editor.w2k.tg_help" : "editor.w2k.edit_help")));

	return h("div", { class: "w2-kpg" }, left, h("div", { class: "w2-col" }, general, trunking, pers));
}

const tgText = (t, c) => (c.params?.followAll ? t("editor.w2k.scan_all") : tgOf(c) ? `${tgOf(c).id}  ${tgOf(c).name}` : t("editor.w2k.tg_none"));

// Trunking: the trunked system's control channels (P25: editable here), listen only, and the full settings
function trunkBox(ctx, s, edit) {
	const { model: m, t, h, button } = ctx;
	const tr = trunkOf(m, s);
	const box = (...kids) => h("div", { class: "w2-box" }, h("h4", {}, t("editor.w2k.trunk_box")), ...kids,
		h("p", { class: "small muted" }, t(`editor.w2k.trunk_help_${s.proto}`)));
	if (!tr) {
		return box(h("p", { class: "small" }, t("editor.w2k.trunk_missing")),
			button(t("editor.w2k.trunk_create"), () => edit(null, () => {
				ensureTrunk(m, s);
				for (const c of personalities(m, m.w2systems.indexOf(s))) c.system = s.trunk;
				syncModes(m);
			})));
	}
	const mod = typeRow(tr.type)?.module;
	const ctl = tr.entries.filter((e) => e.control);
	const rows = [];
	const row = (label, el) => h("div", { class: "form-row" }, h("label", {}, label), el);
	if (mod?.identity) rows.push(row(t("editor.w2k.trunk_identity"), h("input", { type: "text", value: mod.identity(tr.fields), disabled: true })));
	if (s.proto === "p25t") {
		// the control channels as one list of frequencies: the first site's, the rest as they are
		const freqs = ctl.filter((e) => e.cls === 0).map((e) => (e.rxHz / 1e6).toFixed(5).replace(/0+$/, "").replace(/\.$/, "")).join(", ");
		const ctlIn = h("input", { type: "text", value: freqs, placeholder: "851.01250, 851.26250" });
		const err = h("p", { class: "small w2-err" });
		ctlIn.addEventListener("change", () => {
			const parts = ctlIn.value.split(/[,\s;]+/).filter(Boolean);
			const hz = [];
			for (const p of parts) {
				const v = Math.round(Number(p) * 1e6);
				if (!Number.isFinite(v) || v < 30e6 || v > 1e9) return void (err.textContent = t("editor.w2k.trunk_ctl_bad", { v: p }));
				hz.push(v);
			}
			edit(null, () => {
				const kept = tr.entries.filter((e) => !(e.cls === 0 && e.control));
				const group = ctl.find((e) => e.cls === 0)?.group ?? 0;
				// an old entry at the same frequency stays as it was (its site, channel number and inbound frequency)
				const made = hz.map((f) => ctl.find((e) => e.cls === 0 && e.rxHz === f)
					?? { cls: 0, group, control: true, flags: 0, iden: 0, chanNo: 0, rxHz: f, txHz: 0, raw: null });
				tr.entries = [...made, ...kept];
				syncModes(m);
			});
		});
		rows.push(row(t("editor.w2k.trunk_ctl"), ctlIn), err, h("p", { class: "small muted" }, t("editor.w2k.trunk_ctl_help")));
	} else {
		rows.push(row(t("editor.w2k.trunk_ctl"), h("input", { type: "text", value: t("editor.w2k.trunk_ctl_count", { n: ctl.length }), disabled: true })));
	}
	if (!ctl.length) rows.push(h("p", { class: "small w2-err" }, t("editor.w2k.trunk_no_ctl")));
	const listen = h("input", { type: "checkbox", id: "w2-listen" });
	listen.checked = !tr.tx;
	listen.addEventListener("change", () => edit(null, () => {
		tr.tx = !listen.checked;
		if (mod?.noRegField && listen.checked) tr.fields = { ...tr.fields, [mod.noRegField]: false };
	}));
	rows.push(h("div", { class: "form-row" }, h("label", { for: "w2-listen" }, listen, " ", t("editor.w2k.trunk_listen"))));
	return box(h("div", { class: "form-grid" }, ...rows),
		h("div", { class: "w2-btns" }, button(t("editor.w2k.trunk_settings"), () => systemDialog(ctx.api, tr, false), { primary: true })));
}

// The selected talkgroup: its ID (a group contact, made when the codeplug has none) or every call
function talkgroupEdit(ctx, s, c, edit) {
	const { model: m, t, h } = ctx;
	const max = TG_MAX[s.proto];
	const all = !!c.params?.followAll;
	const idIn = h("input", { type: "text", value: tgOf(c)?.id ?? "", maxlength: 8, disabled: all, inputmode: "numeric" });
	const err = h("p", { class: "small w2-err" });
	idIn.addEventListener("change", () => {
		const n = Number(idIn.value.trim());
		if (!(Number.isInteger(n) && n >= 1 && n <= max)) return void (err.textContent = t("editor.w2k.talkgroup_bad", { max }));
		edit(null, () => {
			const g = groupContact(m, n, c.name);
			if (!g) return false;
			c.contact = g;
		});
	});
	const scan = h("input", { type: "checkbox", id: "w2-tgscan" });
	scan.checked = all;
	scan.addEventListener("change", () => edit(null, () => { c.params = { ...(c.params ?? {}), followAll: scan.checked }; }));
	return h("div", { class: "form-grid" },
		h("div", { class: "form-row" }, h("label", {}, t("editor.w2k.talkgroup")), idIn), err,
		h("div", { class: "form-row" }, h("label", { for: "w2-tgscan" }, scan, " ", t("editor.w2k.tg_scan"))));
}

// --- Zone/Channel ---

export function zoneChannelTab(ctx) {
	const { model: m, t, h, button, change } = ctx;
	m.w2systems ??= [];
	const sys = m.w2systems;
	const zones = m.zones;
	if (sel.zone >= zones.length) sel.zone = Math.max(0, zones.length - 1);
	const z = zones[sel.zone];
	const redraw = () => ctx.refresh();
	const edit = (fn) => change(t("editor.undo.edit"), fn);
	const used = (c) => zones.some((zz) => zz.channels.includes(c));
	// A copy no zone uses any more goes
	const tidy = (c) => {
		if (c?.w2link && !used(c)) remove(m, "channels", [c]);
	};

	const addZone = () => edit(() => {
		if (zones.length >= LIMITS.zones) return false;
		zones.push({ name: `Zone ${zones.length + 1}`, channels: [] });
		sel.zone = zones.length - 1;
		sel.entry = 0;
	});
	const delZone = () => z && edit(() => {
		const entries = z.channels.slice();
		zones.splice(sel.zone, 1);
		for (const c of entries) tidy(c);
	});
	const moveZone = (d) => {
		const j = sel.zone + d;
		if (!z || j < 0 || j >= zones.length) return;
		edit(() => {
			[zones[sel.zone], zones[j]] = [zones[j], zones[sel.zone]];
			sel.zone = j;
		});
	};
	const zoneName = h("input", { type: "text", value: z?.name ?? "", maxlength: 16, disabled: !z });
	zoneName.addEventListener("change", () => z && edit(() => { z.name = zoneName.value.trim() || z.name; }));

	// W2WFP (docs/spec/w2wfp.md 18.3): which scan list the zone scans: its own channels, or one of the lists. It is the
	// zone's setting, so it sits with the zone, where it shows without a channel selected
	m.scanLists ??= [];
	if (z && z.scanList && !m.scanLists.includes(z.scanList)) z.scanList = null;
	const scanListSel = h("select", { disabled: !z }, h("option", { value: "" }, t("editor.w2s.own_channels")),
		...m.scanLists.map((l2, i) => h("option", { value: String(i) }, l2.name)));
	scanListSel.value = z?.scanList ? String(m.scanLists.indexOf(z.scanList)) : "";
	scanListSel.addEventListener("change", () => z && edit(() => {
		z.scanList = scanListSel.value === "" ? null : m.scanLists[Number(scanListSel.value)];
	}));

	const left = h("div", { class: "w2-col w2-narrow" },
		h("h3", {}, t("editor.w2k.zone_list")),
		// W2WFP: each zone's scan, its own channels or a list's name (w2wfp.md 19)
		listTable(h, [t("editor.w2k.no"), t("editor.w2k.zone_name"), t("editor.w2k.ch"), t("editor.w2s.scan_col")],
			zones.map((x, i) => [String(i + 1), x.name, String(x.channels.length),
				x.scanList && (m.scanLists ?? []).includes(x.scanList) ? x.scanList.name : t("editor.w2s.own_short")]), sel.zone, (i) => { sel.zone = i; sel.entry = 0; redraw(); }),
		h("div", { class: "form-row" }, h("label", {}, t("editor.w2k.zone_name")), zoneName),
		h("div", { class: "form-row" }, h("label", {}, t("editor.w2s.scan_list")), scanListSel),
		h("p", { class: "small muted" }, t("editor.w2s.zone_pick_help")),
		h("div", { class: "w2-btns" }, button(t("editor.w2k.add"), addZone), button(t("editor.w2k.delete"), delZone, { disabled: !z }),
			button("↑", () => moveZone(-1), { disabled: !z }), button("↓", () => moveZone(1), { disabled: !z }),
			button(t("editor.rr.button"), () => openRrImport(ctx.api), { quiet: true })));
	if (!z) return h("div", { class: "w2-kpg" }, left, h("div", { class: "w2-col" }, h("p", { class: "muted" }, t("editor.w2k.no_zones"))));

	// Channel List
	const entries = z.channels;
	if (sel.entry >= entries.length) sel.entry = Math.max(0, entries.length - 1);
	const e = entries[sel.entry];
	const firstPer = () => {
		for (let i = 0; i < sys.length; i++) {
			const p = personalities(m, i);
			if (p.length) return p[0];
		}
		return m.channels.find((c) => !c.w2link) || null;
	};
	const addEntry = () => edit(() => {
		const p = (e && (e.w2link || e)) || firstPer();
		if (!p || entries.length >= LIMITS.zoneChannels) return false;
		entries.push(p);
		sel.entry = entries.length - 1;
	});
	const delEntry = () => e && edit(() => {
		entries.splice(sel.entry, 1);
		tidy(e);
	});
	const moveEntry = (d) => {
		const j = sel.entry + d;
		if (!e || j < 0 || j >= entries.length) return;
		edit(() => {
			[entries[sel.entry], entries[j]] = [entries[j], entries[sel.entry]];
			sel.entry = j;
		});
	};
	const middle = h("div", { class: "w2-col w2-narrow" },
		h("h3", {}, t("editor.w2k.channel_list"), h("span", { class: "small muted" }, `  ${t("editor.w2k.total")} ${entries.length}/${LIMITS.zoneChannels}`)),
		listTable(h, [t("editor.w2k.no"), t("editor.w2k.channel_name")], entries.map((c, i) => [String(i + 1), c.name]), sel.entry,
			(i) => { sel.entry = i; redraw(); }),
		h("div", { class: "w2-btns" }, button(t("editor.w2k.add"), addEntry), button(t("editor.w2k.delete"), delEntry, { disabled: !e }),
			button("↑", () => moveEntry(-1), { disabled: !e }), button("↓", () => moveEntry(1), { disabled: !e })));
	if (!e) return h("div", { class: "w2-kpg" }, left, middle, h("div", { class: "w2-col" }, h("p", { class: "muted" }, t("editor.w2k.no_entries"))));

	// Personality Assignment
	const p = e.w2link || e;
	const pSys = p.w2sys >= 0 && p.w2sys < sys.length ? p.w2sys : -1;
	const sysSel = h("select", {}, ...sys.map((x, i) => h("option", { value: String(i) }, `${i + 1}: ${x.name}`)),
		pSys < 0 ? h("option", { value: "-1" }, t("editor.w2k.unassigned_sys")) : null);
	sysSel.value = String(pSys);
	const plist = pSys >= 0 ? personalities(m, pSys) : m.channels.filter((c) => !(c.w2sys >= 0 && c.w2sys < sys.length) && !c.w2link);
	const perSel = h("select", {}, ...plist.map((c, i) => h("option", { value: String(i) }, `${i + 1}: ${c.name}`)));
	perSel.value = String(plist.indexOf(p));
	// Put personality np at this entry: an own name or Scan Add carries over as a linked copy of np
	const assign = (np) => edit(() => {
		const keepName = e.w2link && e.name !== e.w2link.name ? e.name : null;
		const skip = e.zoneSkip !== p.zoneSkip ? e.zoneSkip : null;
		let next = np;
		if (keepName != null || skip != null) {
			next = { ...np, number: null, w2link: np };
			followPersonality(next);
			next.name = keepName ?? np.name;
			next.zoneSkip = skip ?? np.zoneSkip;
			m.channels.push(next);
			numberAll(m);
		}
		entries[sel.entry] = next;
		tidy(e);
	});
	sysSel.addEventListener("change", () => {
		const first = personalities(m, Number(sysSel.value))[0];
		if (first) assign(first);
		else sysSel.value = String(pSys);
	});
	perSel.addEventListener("change", () => assign(plist[Number(perSel.value)]));

	// This entry's own name or Scan Add: a linked copy where it differs from the personality, the personality where not
	const own = (name, zoneSkip) => edit(() => {
		if (name === p.name && zoneSkip === p.zoneSkip) {
			entries[sel.entry] = p;
			tidy(e);
			return;
		}
		if (e.w2link) {
			e.name = name;
			e.zoneSkip = zoneSkip;
			return;
		}
		const c = { ...p, number: null, w2link: p };
		followPersonality(c);
		c.name = name;
		c.zoneSkip = zoneSkip;
		m.channels.push(c);
		numberAll(m);
		entries[sel.entry] = c;
	});
	const chName = h("input", { type: "text", value: e.name, maxlength: 16 });
	chName.addEventListener("change", () => own(chName.value.trim() || p.name, e.zoneSkip));
	const scanAdd = h("input", { type: "checkbox", id: "w2-scanadd" });
	scanAdd.checked = !e.zoneSkip;
	scanAdd.addEventListener("change", () => own(e.name, !scanAdd.checked));

	const proto = pSys >= 0 ? sys[pSys].proto : protoOf(p);
	const tr = pSys >= 0 ? trunkOf(m, sys[pSys]) : null;
	const tg = TRUNK[proto] && p.kind === TRUNK[proto].kind;
	const info = tg ? [
		[t("editor.w2k.protocol"), t("editor.w2k.proto_" + proto)],
		[t("editor.w2k.tg_col"), tgText(t, p)],
		...(tr ? [[t("editor.w2k.trunk_identity"), typeRow(tr.type)?.module.identity?.(tr.fields) ?? ""],
			[t("editor.w2k.trunk_ctl"), tr.entries.filter((e) => e.control && e.rxHz).map((e) => mhz(e.rxHz)).join(", ") || "—"]] : []),
		[t("editor.w2k.power"), powerText(t, p)],
	] : [
		[t("editor.w2k.protocol"), t("editor.w2k.proto_" + ((TRUNK[proto] || proto === "mixed" ? protoOf(p) : proto) || "fm"))],
		[t("editor.w2k.rx_mhz"), mhz(p.rxHz)], [t("editor.w2k.tx_mhz"), txOk(p) ? mhz(p.txHz) : t("editor.w2k.rx_only")],
		[t("editor.w2k.spacing"), spacingText(p)],
		...(p.kind === 4 && p.params ? [[t("editor.w2k.ran"), `${p.params.rxRan} / ${p.params.txRan}`]] : []),
		...(p.kind === 2 && p.params ? [[t("editor.w2k.nac"), `${hex3(p.params.rxNac)} / ${hex3(p.params.txNac)}`]] : []),
		...(protoOf(p) === "dmr" ? [[t("editor.w2k.cc"), String(p.colorCode)], [t("editor.w2k.slot"), String(p.timeslot)]] : []),
		...(protoOf(p) === "fm" ? [[t("editor.w2k.qt_dec"), p.rxTone || t("editor.none")], [t("editor.w2k.qt_enc"), p.txTone || t("editor.none")]] : []),
		[t("editor.w2k.power"), powerText(t, p)],
	];
	const right = h("div", { class: "w2-col" },
		h("div", { class: "w2-box" }, h("h4", {}, t("editor.w2k.assignment")),
			h("div", { class: "form-grid" }, h("div", { class: "form-row" }, h("label", {}, t("editor.w2k.system")), sysSel),
				h("div", { class: "form-row" }, h("label", {}, t("editor.w2k.personality")), perSel)),
			h("h4", {}, t("editor.w2k.info")),
			h("dl", { class: "w2-info" }, ...info.flatMap(([k, v]) => [h("dt", {}, k), h("dd", {}, v)])),
			button(t("editor.w2k.edit_personality"), () => ctx.openChannel(p), { quiet: true })),
		h("div", { class: "w2-box" }, h("h4", {}, t("editor.w2k.channel_info")),
			h("div", { class: "form-grid" }, h("div", { class: "form-row" }, h("label", {}, t("editor.w2k.channel_name")), chName),
				h("div", { class: "form-row" }, h("label", { for: "w2-scanadd" }, scanAdd, " ", t("editor.w2k.scan_add")))),
			e.w2link ? h("p", { class: "small muted" }, t("editor.w2k.linked", { name: p.name })) : null));
	return h("div", { class: "w2-kpg" }, left, middle, right);
}
