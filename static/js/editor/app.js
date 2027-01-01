// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// Copyright (c) 2026 lyra XE1POC (changes)
// The Codeplug Editor page: a codeplug from a file or a radio, edited in tables and forms, saved to a file or
// written back to the radio. Everything runs in the page; the codeplug never leaves it unless the user puts it in a
// bug report (report.js). The working codeplug is kept in this browser (IndexedDB) so a reload doesn't lose edits.

import { openRrImport } from "./rrwizard.js";
import { w2RadioPart } from "./w2radio.js?v=434d1e9f48";
import { personalityTab } from "./kpg.js?v=05b742e8a8";
import { scanTab } from "./scan.js?v=df6ef3c42a";
import { talkgroupsTab } from "./talkgroups.js?v=6e262ed6d7";
import { isTalkgroup } from "../codeplug/contactfolders.js?v=682c5c42c6";
import { supportAfterSuccess } from "../support.js?v=10ba9525e4";
import { h, t, ROOT, HOME, button, notice, download, progressBar, num as fmtNum, date as fmtDate } from "../flasher/dom.js?v=e2c534bcab";
import { equal } from "../flasher/bytes.js?v=b13dcbcbc9";
import { SerialStream, serialSupported, serialApi, N2UGS_USB, browserErrorKey, knownRadioPort } from "../flasher/link.js?v=133367856f";
import { CodeplugImage, IDDB_HEADER, EDITOR_REGIONS } from "../codeplug/image.js?v=703fd88836";
import { decode, encode, empty, remove, validate, newChannel, newContact, numberAll, assignNumbers } from "../codeplug/model.js?v=8e54b41c33";
import { LIMITS, decodeGeneral } from "../codeplug/records.js?v=35cfc1ecc9";
import { BOOT_IMAGE_EDGE, packBootImage } from "../codeplug/bootimage.js?v=07cf76cb91";
import { CpsSerial, TransportError, estimate, keepIdentity, IDENTITY, iddbRanges } from "../codeplug/transport.js?v=8c88c38a4b";
import { FastError } from "../codeplug/fastlink.js?v=4a17f375e3";
import { areaForWrite, KEYS, RECORD_KEYS, SIG_STEPS, SIG_HZ_MAX, SIG_HZ_UNIT, SIG_MS_MAX, recordValid, sameRecord } from "../codeplug/kv.js?v=c53c22b580";
import { toSerial, CLICK_WAIT_MS } from "../flasher/netmode.js?v=ebc3e0e00a";
import { convert as convertDb, readHeader as dbHeader } from "../codeplug/iddb.js?v=516acbc38e";
import { convertIddb, iddbEnd } from "../codeplug/sources/output.js?v=67614fda51";
import { FakeCpsRadio } from "../codeplug/fakecps.js?v=15dc15e7a8";
import { Grid } from "./grid.js?v=d5a9ab286c";
import { History } from "./undo.js?v=e35edbc824";
import { unitHex, mdcIddbChanged } from "../codeplug/mdcunits.js?v=2f7643dc8e";
import { mdcHex, parseMdcId } from "../codeplug/mdctx.js?v=0279d31f35";
import { FIRE_MAX, QC2_GROUPS, newFireTone, playFire } from "../codeplug/firetones.js?v=868c54c298";
import { ID_RANGE_MAX, newIdRange } from "../codeplug/idranges.js?v=f9fbec4b54";
import { WX_ROOM_MAX, newWxRoom } from "../codeplug/wxrooms.js?v=a6464a9815";
import { DTMF_DIGITS, DTMF_MS_MIN, DTMF_MS_MAX, emptyDtmf, dtmfDigitsOk, normDigits, newClearToken } from "../codeplug/dtmfsig.js";
import { SELCALL_TONES, SELCALL_LEAD_MAX, emptySelcall, selcallIdOk } from "../codeplug/selcall.js";
import { bulkColumns, columns, channelForm, formDialog, membersDialog, refLabel, parseAreaKey } from "./views.js?v=b23c48b219";
import { systemsTab, systemsShown, modeSettingsPart, keyringPart } from "./modesview.js?v=6350e5a294";
import { drawBootPreview, BOOT_PREVIEW_WIDTH, BOOT_PREVIEW_HEIGHT } from "./bootpreview.js?v=81b37ee323";
import { syncModes, withoutSecrets, MODE_KEY } from "../codeplug/channelmodes.js?v=f2a90a5c1f";
import { openFile, saveBytes, secretFreeBytes, stockAesAreaForWrite, tftpBytes, datedName, FileError, imageFrom, saveDraft, loadDraft, clearDraft } from "./files.js?v=e22dd42b8a";
import { extensions } from "./extensions.js?v=f1b127df20";
import "./parts.js?v=babe0c2c38";
import { aprsMapTab } from "./aprsmappart.js?v=be7784c691";
import * as diag from "../diag.js?v=0363cffb3c";
import { initReporting, reportedLine } from "../report.js?v=f731d27c9a";
import { initUsage, reportWrite } from "./usage.js?v=0af4d388d2";
import { updateFor } from "../flasher/version.js?v=7514186121";

const CABLES = [0x0403, 0x1A86, 0x10C4, 0x067B].map((usbVendorId) => ({ usbVendorId }));
// The rail's groups (N2UGS CPS); every tab in TABS sits in one
const TAB_GROUPS = [
	["", ["radio"]],
	["memory", ["channels", "zones", "w2scan", "w2pers"]],
	["calling", ["talkgroups", "contacts", "idRanges", "rxLists", "dtmfContacts", "mdcUnits", "fireTones"]],
	["network", ["systems", "aprs", "aprsMap", "wxRooms", "iddb"]],
	["check", ["problems"]],
];
// 20 px line icons, drawn for this editor
const TAB_ICONS = {
	radio: "M8 7h8a1 1 0 0 1 1 1v12a1 1 0 0 1-1 1H8a1 1 0 0 1-1-1V8a1 1 0 0 1 1-1zM14 7V2M9.5 11h5M9.5 14.5h1M13.5 14.5h1M9.5 17.5h1M13.5 17.5h1",
	channels: "M8 6h12M8 12h12M8 18h12M4 6h.01M4 12h.01M4 18h.01",
	zones: "M12 3l9 5-9 5-9-5 9-5zM3 13l9 5 9-5",
	w2scan: "M12 12l6.5-4.5M21 12a9 9 0 1 1-9-9M16.5 12A4.5 4.5 0 1 1 12 7.5",
	w2pers: "M4 5h16v14H4zM9 10.5a2 2 0 1 0 0-.01M6.5 16c.6-1.6 1.6-2.5 2.5-2.5s1.9.9 2.5 2.5M14 10h3.5M14 13.5h3.5",
	talkgroups: "M8.5 11a3 3 0 1 0 0-6 3 3 0 0 0 0 6zM2.5 20c.8-3.3 3.1-5 6-5s5.2 1.7 6 5M16 11a2.5 2.5 0 1 0 0-5M18 15c1.8.6 3 2.2 3.5 4.5",
	contacts: "M6 3h12a1 1 0 0 1 1 1v16a1 1 0 0 1-1 1H6zM12 11.5a2.5 2.5 0 1 0 0-5 2.5 2.5 0 0 0 0 5zM8.5 17c.7-1.8 2-2.8 3.5-2.8s2.8 1 3.5 2.8M4 7h2M4 12h2M4 17h2",
	idRanges: "M4 6h16M4 18h16M7 6v12M17 6v12M10 12h4M10 10.5L8.5 12l1.5 1.5M14 10.5l1.5 1.5-1.5 1.5",
	rxLists: "M4 13h4l2 3h4l2-3h4M4 13l2.5-8h11L20 13v6H4zM9 9h6",
	dtmfContacts: "M6 4h.01M12 4h.01M18 4h.01M6 10h.01M12 10h.01M18 10h.01M6 16h.01M12 16h.01M18 16h.01M12 21h.01",
	mdcUnits: "M4 7h11v10H4zM15 10l5-3v10l-5-3M7 10h2M7 13h5",
	wxRooms: "M12 20a1.5 1.5 0 1 0 0-3 1.5 1.5 0 0 0 0 3zM8.5 14.5a5 5 0 0 1 7 0M5.5 11.5a9.2 9.2 0 0 1 13 0M2.5 8.5a13.4 13.4 0 0 1 19 0",
	fireTones: "M12 3c1.5 3.2 5 5.4 5 10a5 5 0 0 1-10 0c0-2.2 1-3.8 2.2-5 .3 1.6 1 2.6 2 3 .1-3 .3-5.4.8-8zM10.5 17.5a1.5 1.5 0 0 0 3 0c0-1-.8-1.8-1.5-2.8-.7 1-1.5 1.8-1.5 2.8z",
	aprs: "M12 21s-6.5-6-6.5-11a6.5 6.5 0 0 1 13 0c0 5-6.5 11-6.5 11zM12 12.5a2.5 2.5 0 1 0 0-5 2.5 2.5 0 0 0 0 5z",
	aprsMap: "M3 6l6-2 6 2 6-2v14l-6 2-6-2-6 2zM9 4v14M15 6v14",
	systems: "M12 10v11M8.5 21h7M12 10a2 2 0 1 0 0-.01M7.8 5.8a6 6 0 0 0 0 8.4M16.2 5.8a6 6 0 0 1 0 8.4M5 3a10 10 0 0 0 0 14M19 3a10 10 0 0 1 0 14",
	iddb: "M12 3c4.4 0 8 1.3 8 3s-3.6 3-8 3-8-1.3-8-3 3.6-3 8-3zM4 6v6c0 1.7 3.6 3 8 3s8-1.3 8-3V6M4 12v6c0 1.7 3.6 3 8 3s8-1.3 8-3v-6",
	problems: "M12 3.5l9.5 16.5h-19zM12 10v4.5M12 17.5h.01",
};
function docIcon() {
	const NS = "http://www.w3.org/2000/svg";
	const svg = document.createElementNS(NS, "svg");
	svg.setAttribute("viewBox", "0 0 24 24");
	svg.setAttribute("class", "ed-doc-icon");
	svg.setAttribute("aria-hidden", "true");
	const path = document.createElementNS(NS, "path");
	path.setAttribute("d", "M7 3h7l5 5v12a1 1 0 0 1-1 1H7a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1zM14 3v5h5M9.5 13h5M9.5 16.5h5");
	svg.append(path);
	return svg;
}
function tabIcon(k) {
	const NS = "http://www.w3.org/2000/svg";
	const svg = document.createElementNS(NS, "svg");
	svg.setAttribute("viewBox", "0 0 24 24");
	svg.setAttribute("class", "ed-tab-icon");
	svg.setAttribute("aria-hidden", "true");
	const path = document.createElementNS(NS, "path");
	path.setAttribute("d", TAB_ICONS[k] || TAB_ICONS.channels);
	svg.append(path);
	return svg;
}

const TABS = ["radio", "channels", "zones", "w2scan", "w2pers", "talkgroups", "contacts", "idRanges", "rxLists", "dtmfContacts", "mdcUnits", "fireTones", "aprs", "aprsMap", "wxRooms", "systems", "iddb", "problems"];
const TABLE_MAX = { channels: LIMITS.channels, zones: LIMITS.zones, contacts: LIMITS.contacts, rxLists: LIMITS.rxLists, dtmfContacts: LIMITS.dtmfContacts, aprs: LIMITS.aprs, fireTones: FIRE_MAX, idRanges: ID_RANGE_MAX, wxRooms: WX_ROOM_MAX, mdcUnits: 65536 * 68 };	// MDC units: the ID database's, not contact slots

const S = {
	model: null,
	history: new History(),
	fileName: "codeplug",
	dirty: false,
	tab: location.hash === "#startup-image" ? "radio" : "channels",
	grid: null,
	radios: [],
	conn: null,		// {transport, radio, image: the radio's bytes as last read or written, cable}
	lastRadioImage: null,	// the last connection's image, for a bug report after it closed
	iddbChanged: false,
	sim: location.hash.startsWith("#sim"),		// #sim-foreign: a radio still holding stock data in its settings area
	filter: {},
};

const root = document.getElementById("editor");
const toolbar = h("div", { class: "ed-toolbar" });
const status = h("div", { class: "ed-status small muted", "aria-live": "polite" });
const tabs = h("nav", { class: "ed-tabs", role: "tablist", "aria-label": t("editor.tabs") });
const view = h("div", { class: "ed-view" });
const messages = h("div", { class: "ed-messages", "aria-live": "polite" });

// --- Model changes ---

function load(model, name, { fromRadio = false, stockAes = false } = {}) {
	S.model = model;
	S.stockAes = stockAes;
	S.fromRadio = fromRadio;
	S.fileName = name;
	S.history.reset();
	S.dirty = false;
	S.iddbChanged = false;
	S.iddbSkipped = null;
	if (!fromRadio && S.conn) S.conn.dbKnown = false;
	refresh();
	draftSoon();
}

// Run fn as one undoable change
function change(label, fn) {
	S.history.record(S.model, label);
	const r = fn();
	if (r === false) {
		S.history.cancel();
		return false;
	}
	S.dirty = true;
	refresh();
	draftSoon();
	return true;
}

let draftTimer = null;
function draftSoon() {
	clearTimeout(draftTimer);
	draftTimer = setTimeout(() => {
		try {
			saveDraft({ bytes: secretFreeBytes(encode(S.model)), name: S.fileName, dirty: S.dirty, at: new Date().toISOString() });
		} catch {
			// an invalid model can't be encoded yet; the next change saves it
		}
	}, 800);
}

// report: a failure worth a bug report gets the way to make one
// report: the record of the error shown (diag.error's return): under the message, that it was sent automatically, or
// how to report it
function say(text, kind = "info", { report = null, offerSupport = false } = {}) {
	if (kind === "bad") diag.note(`shown: ${text}`);
	const n = h("div", { class: `notice ${kind}` }, h("p", {}, text));
	const line = report ? reportedLine(report) : null;
	if (line) n.append(line);
	if (offerSupport) supportAfterSuccess(n);
	const close = button("×", () => n.remove(), { quiet: true });
	close.setAttribute("aria-label", t("editor.dismiss"));
	n.prepend(close);
	close.classList.add("ed-dismiss");
	messages.replaceChildren(n);
}

// --- Rendering ---

function problems() {
	return validate(S.model, { bands: S.conn?.radio?.bands_hz || null, features: features() });
}

// The connected radio's firmware features (its probe), which say the channel modes it runs; null without a radio
function features() {
	return S.conn ? S.conn.probe?.features ?? "" : null;
}

function refresh() {
	const p = problems();
	const errors = p.filter((x) => x.level === "error").length;
	renderToolbar(errors);
	const counts = {
		channels: S.model.channels.length, zones: S.model.zones.length, contacts: S.model.contacts.length,
		rxLists: S.model.rxLists.length, dtmfContacts: S.model.dtmfContacts.length, aprs: S.model.aprs.length,
		fireTones: (S.model.fireTones ??= []).length,
		idRanges: (S.model.idRanges ??= []).length,
		wxRooms: (S.model.wxRooms ??= []).length,
		mdcUnits: (S.model.mdcUnits ??= []).length,
		systems: S.model.systems?.length || 0, w2scan: S.model.scanLists?.length || 0, w2pers: S.model.w2systems?.length || 0,
		talkgroups: S.model.contacts.filter(isTalkgroup).length, iddb: S.model.iddb?.count || 0, problems: p.length,
	};
	// the Systems tab only where a mode that has systems is offered, or the codeplug has systems
	// The rail (N2UGS CPS): the tabs in groups, each with its icon and count
	const shown = TABS.filter((k) => k !== "systems" || systemsShown(S.model, features()));
	const items = [];
	for (const [group, keys] of TAB_GROUPS) {
		const here = keys.filter((k) => shown.includes(k));
		if (!here.length) continue;
		if (group) items.push(h("div", { class: "ed-rail-label", "aria-hidden": "true" }, t(`editor.group.${group}`)));
		for (const k of here) {
			const tab = h("button", { type: "button", role: "tab", "aria-selected": String(S.tab === k), "data-tab": k,
				class: k === "problems" && errors ? "has-errors" : "", onclick: () => show(k) },
				tabIcon(k), h("span", { class: "ed-tab-name" }, t(`editor.tab.${k}`)),
				k in counts && k !== "radio" ? h("span", { class: "ed-count" }, String(counts[k])) : null);
			items.push(tab);
		}
	}
	tabs.replaceChildren(...items);
	const conn = S.conn ? t("editor.status.connected", { radio: S.conn.radio.name }) : "";
	// The document line: the file, saved or not (a dot that is a word too), the radio when connected
	status.replaceChildren(
		h("span", { class: "ed-file" }, S.fileName || t("editor.tab.channels")),
		h("span", { class: `ed-state ${S.dirty ? "is-dirty" : "is-saved"}` }, S.dirty ? t("editor.status.unsaved") : t("editor.status.saved")),
		conn ? h("span", { class: "ed-conn" }, conn) : "");
	renderView(p);
}

function show(tab) {
	S.tab = tab;
	S.grid = null;
	refresh();
}

function renderToolbar(errors) {
	const save = h("details", { class: "ed-menu" }, h("summary", { class: "btn" }, t("editor.save")),
		h("div", { class: "ed-menu-list" },
			button(t("editor.save.bin"), () => saveFile("bin")),
			button(t("editor.save.tftp"), () => saveFile("tftp")),
			...extensions.saveItems(api()).map(([label, fn]) => button(label, fn))));
	save.addEventListener("click", (e) => {
		if (e.target.closest(".ed-menu-list button")) save.open = false;
	});
	const input = h("input", { type: "file", accept: ".bin,.data,.zip,.yaml,.yml,.csv,.txt", hidden: true, onchange: async () => {
		const f = input.files?.[0];
		input.value = "";
		if (f) await openPicked(f.name, new Uint8Array(await f.arrayBuffer()));
	} });
	toolbar.replaceChildren(
		h("div", { class: "ed-group" },
			button(t("editor.new"), newCodeplug),
			button(t("editor.open"), () => input.click()), input,
			save),
		h("div", { class: "ed-group" },
			button(t("editor.read"), readRadio),
			button(t("editor.write"), writeRadio, { primary: true })),
		h("div", { class: "ed-group" },
			button(t("editor.undo"), undo, { disabled: !S.history.canUndo, quiet: true }),
			button(t("editor.redo"), redo, { disabled: !S.history.canRedo, quiet: true })),
	);
}

function renderView(p) {
	const tab = S.tab;
	if (tab === "radio") return view.replaceChildren(radioTab());
	// RadioWorks (W2WFP) screens: scan lists, KPG-style personalities, talkgroups with folders and RadioReference import
	if (tab === "w2scan") return view.replaceChildren(scanTab(kpgCtx()));
	if (tab === "w2pers") return view.replaceChildren(personalityTab(kpgCtx()));
	if (tab === "talkgroups") return view.replaceChildren(
		h("div", { class: "w2-btns" }, button(t("editor.w2c.import_tg"), () => openRrImport(api()), { quiet: true })),
		talkgroupsTab(kpgCtx(), "tg"));
	if (tab === "iddb") return view.replaceChildren(extensions.iddbTab(api()));
	if (tab === "aprsMap") return view.replaceChildren(aprsMapTab(api()));	// N2UGS
	if (tab === "systems") return view.replaceChildren(systemsTab(api(), features()));
	if (tab === "problems") return view.replaceChildren(problemsTab(p));
	// a table: keep the grid (focus, sort, selection) when only its rows changed
	if (S.grid && S.grid.table === tab) {
		S.grid.g.setRows(S.model[tab]);
		S.grid.update();
		return;
	}
	const g = new Grid({
		columns: columns(tab, S.model, t, { features: features() }), rows: S.model[tab], t, empty: t(`editor.empty.${tab}`),
		onChange: (row, col, value) => {
			let err = null;
			change(t("editor.undo.edit"), () => {
				err = col.set(row, value);
				return err ? false : undefined;
			});
			return err;
		},
		onSelect: () => S.grid?.update(),
		onOpen: tab === "channels" || tab === "zones" || tab === "rxLists" ? (r) => openRecord(tab, r) : null,
	});
	g.filter = S.filter[tab] || "";
	g.render();
	const filter = h("input", { type: "search", class: "ed-filter", placeholder: t("editor.filter"), "aria-label": t("editor.filter"), value: g.filter,
		oninput: (e) => {
			S.filter[tab] = e.target.value;
			g.setFilter(e.target.value);
		} });
	const actions = h("div", { class: "ed-actions" });
	const update = () => actions.replaceChildren(...tableActions(tab, g));
	S.grid = { table: tab, g, update };
	update();
	view.replaceChildren(h("div", { class: "ed-bar" }, actions, filter), g.el);
}

function tableActions(tab, g) {
	const sel = g.selection();
	const full = S.model[tab].length >= TABLE_MAX[tab];
	const numbered = tab !== "zones";
	const out = [
		// first, so it sits above the row checkboxes it acts on; not on a table with nothing it can set (zones, RX lists)
		bulkColumns(tab, S.model, t, { features: features() }).length ? button(sel.length ? t("editor.bulk_edit_n", { n: sel.length }) : t("editor.bulk_edit"), () => bulkSet(tab, g), { disabled: sel.length < 2 }) : null,
		button(t("editor.add"), () => addRecord(tab, g), { disabled: full }),
		button(t("editor.duplicate"), () => duplicate(tab, g), { disabled: full || !g.targets().length }),
		button(t("editor.delete"), () => del(tab, g), { disabled: !g.targets().length, danger: true }),
		button(t("editor.move_up"), () => move(tab, g, -1), { disabled: !g.targets().length, quiet: true }),
		button(t("editor.move_down"), () => move(tab, g, 1), { disabled: !g.targets().length, quiet: true }),
	].filter(Boolean);
	if (tab === "mdcUnits") return out;	// no renumbering: a unit is known by its ID
	if (tab === "fireTones") {
		const one = g.targets().length === 1 ? g.targets()[0] : null;
		out.push(button(t("editor.fire.play"), () => playFire(one), { disabled: !one || !(one.dtmf || one.a > 0), quiet: true }),
			button(t("editor.fire.chart"), () => toneChart(g), { disabled: !one || !!one.dtmf, quiet: true }));
		return out;
	}
	if (numbered) out.push(button(t("editor.renumber"), () => renumber(tab), { quiet: true }));
	out.push(...extensions.tableActions(tab, api()));
	return out;
}

// --- Fire tones (N2UGS) ---

// "DEPT 1", "DEPT 2", ...: a name of at most 10 characters not in use
function fireName(list) {
	const names = new Set(list.map((d) => d.name));
	let i = list.length + 1;
	while (names.has(`DEPT ${i}`)) i++;
	return `DEPT ${i}`;
}

// The Motorola Quick Call II chart: a tone sets the selected department's tone A or B
function toneChart(g) {
	const d = g.targets()[0];
	if (!d) return;
	let which = "a";
	const pickA = h("button", { type: "button", class: "btn fire-which is-on", onclick: () => setWhich("a") }, t("editor.fire.set_a"));
	const pickB = h("button", { type: "button", class: "btn fire-which", onclick: () => setWhich("b") }, t("editor.fire.set_b"));
	const now = h("p", { class: "fire-now" });
	const said = () => now.replaceChildren(h("strong", {}, d.name), ` ${d.a ? d.a.toFixed(1) : "–"} Hz` +
		(d.b ? ` → ${d.b.toFixed(1)} Hz` : ` (${t("editor.fire.long")})`));
	const setWhich = (w) => {
		which = w;
		pickA.classList.toggle("is-on", w === "a");
		pickB.classList.toggle("is-on", w === "b");
	};
	const rows = QC2_GROUPS.map(([grp, tones]) => h("div", { class: "fire-group" },
		h("span", { class: "fire-group-name" }, t("editor.fire.group", { n: grp })),
		...tones.map((hz) => h("button", { type: "button", class: "fire-tone", title: `${hz.toFixed(1)} Hz`, onclick: () => {
			change(t("editor.undo.edit"), () => { d[which] = hz; if (which === "b" && !d.bS) d.bS = 3; });
			said();
			if (which === "a") setWhich("b");
		} }, hz.toFixed(1)))));
	said();
	const dlg = h("dialog", { class: "confirm editor-dialog fire-chart" },
		h("h2", {}, t("editor.fire.chart_title")),
		h("p", { class: "small muted" }, t("editor.fire.chart_help")),
		h("div", { class: "fire-which-row" }, pickA, pickB),
		now,
		h("div", { class: "fire-groups" }, ...rows),
		h("div", { class: "confirm-actions" },
			button(t("editor.fire.play"), () => playFire(d), { quiet: true }),
			button(t("editor.close"), () => dlg.close(), { primary: true })));
	dlg.addEventListener("close", () => dlg.remove());
	document.body.append(dlg);
	dlg.showModal();
}

// --- Table actions ---

function blank(tab) {
	const n = (base) => {
		const names = new Set(S.model[tab].map((x) => x.name));
		let i = S.model[tab].length + 1;
		while (names.has(`${base} ${i}`)) i++;
		return `${base} ${i}`;
	};
	switch (tab) {
	case "channels": return newChannel({ name: n(t("editor.new.channel")) });
	case "contacts": return newContact({ name: n(t("editor.new.contact")), id: 9 });
	case "zones": return { name: n(t("editor.new.zone")), channels: [] };
	case "rxLists": return { number: null, name: n(t("editor.new.rx_list")), contacts: [] };
	case "dtmfContacts": return { number: null, name: n(t("editor.new.dtmf")), code: "0" };
	case "mdcUnits": {
		// the next unit ID free in the shared list
		const used = new Set(S.model.mdcUnits.filter((u) => u.zone == null).map((u) => u.unit));
		let unit = 1;
		while (used.has(unit) && unit < 0xFFFE) unit++;
		return { number: null, zone: null, unit, name: `UNIT ${unitHex(unit)}` };
	}
	case "fireTones": return newFireTone(fireName(S.model.fireTones));
	case "idRanges": return newIdRange(S.model.idRanges);
	case "wxRooms": return newWxRoom(S.model.wxRooms);
	case "aprs": return { number: null, name: "APRS", ssid: 7, lat: 0, lon: 0, path1: "WIDE1-1", path2: "", symTable: "/", symCode: ">", comment: "", txHz: 0, baud300: false, useFixed: false, qsy: false, silent: false, ambiguity: 0 };
	}
}

function addRecord(tab, g) {
	const r = blank(tab);
	change(t("editor.undo.add"), () => {
		S.model[tab].push(r);
		if (tab !== "zones" && tab !== "mdcUnits") assignNumbers(S.model[tab], TABLE_MAX[tab]);
	});
	g.focusRow(r);
	if (tab === "zones" || tab === "rxLists") openRecord(tab, r);
}

function duplicate(tab, g) {
	const src = g.targets();
	const room = TABLE_MAX[tab] - S.model[tab].length;
	change(t("editor.undo.duplicate"), () => {
		for (const r of src.slice(0, room)) {
			const c = { ...r, number: null, name: (r.name + " +").slice(0, tab === "aprs" ? LIMITS.aprsName : LIMITS.name) };
			for (const k of Object.keys(c)) if (Array.isArray(c[k])) c[k] = c[k].slice();
			S.model[tab].push(c);
		}
		if (tab !== "zones" && tab !== "mdcUnits") assignNumbers(S.model[tab], TABLE_MAX[tab]);
	});
}

function del(tab, g) {
	const items = g.targets();
	if (!items.length) return;
	const go = () => change(t("editor.undo.delete"), () => remove(S.model, tab, items));
	if (items.length === 1) return go();
	confirmDialog(t("editor.delete_confirm", { n: items.length }), t("editor.delete"), go);
}

function move(tab, g, d) {
	const items = g.targets();
	change(t("editor.undo.move"), () => {
		if (tab === "zones") {
			const list = S.model.zones;
			const idx = items.map((x) => list.indexOf(x)).sort((a, b) => (d < 0 ? a - b : b - a));
			for (const i of idx) {
				const j = i + d;
				if (j < 0 || j >= list.length || items.includes(list[j])) continue;
				[list[i], list[j]] = [list[j], list[i]];
			}
			return;
		}
		// numbered records swap numbers with their neighbor in number order
		const list = [...S.model[tab]].sort((a, b) => a.number - b.number);
		const idx = items.map((x) => list.indexOf(x)).sort((a, b) => (d < 0 ? a - b : b - a));
		for (const i of idx) {
			const j = i + d;
			if (j < 0 || j >= list.length || items.includes(list[j])) continue;
			[list[i].number, list[j].number] = [list[j].number, list[i].number];
			[list[i], list[j]] = [list[j], list[i]];
		}
		S.model[tab].sort((a, b) => a.number - b.number);
	});
	g.sort = null;
	g.render();
}

function renumber(tab) {
	change(t("editor.undo.renumber"), () => {
		const list = [...S.model[tab]].sort((a, b) => a.number - b.number);
		list.forEach((r, i) => (r.number = i + 1));
		S.model[tab] = list;
	});
}

function bulkSet(tab, g) {
	const rows = g.selection();
	const cols = bulkColumns(tab, S.model, t, { features: features(), rows });
	if (!cols.length) return;
	const pickCol = h("select", { id: "bulk-field" }, ...cols.map((c, i) => h("option", { value: String(i) }, c.label)));
	const slot = h("div", { class: "form-row" });
	const errs = h("p", { class: "notice bad", hidden: true });
	let input;
	const fill = () => {
		const c = cols[pickCol.selectedIndex];
		if (c.type === "select") {
			const opts = c.options(rows[0]);
			input = h("select", {}, ...opts.map(([, label], i) => h("option", { value: String(i) }, label)));
			input._opts = opts;
			// what the channels have now; nothing chosen yet when they differ or it isn't in the list
			if (c.currentBulk) {
				const now = c.currentBulk(rows[0]), mixed = rows.some((r) => c.currentBulk(r) !== now);
				const at = mixed ? -1 : opts.findIndex(([v]) => v === now);
				if (at < 0) input.prepend(h("option", { value: "", disabled: true }, t(mixed ? "editor.bulk_mixed_privacy" : "editor.bulk_choose_privacy")));
				input.value = at < 0 ? "" : String(at);
			}
		} else if (c.type === "bool") {
			input = h("select", {}, h("option", { value: "1" }, t("editor.yes")), h("option", { value: "0" }, t("editor.no")));
		} else input = h("input", { type: "text" });
		input.id = "bulk-value";
		slot.replaceChildren(h("label", { for: "bulk-value" }, t("editor.value")), input);
	};
	pickCol.addEventListener("change", fill);
	fill();
	const fields = h("div", { class: "form-grid form-list" },
		h("div", { class: "form-row" }, h("label", { for: "bulk-field" }, t("editor.field")), pickCol), slot);
	dialog(t("editor.bulk_edit_n", { n: rows.length }), [fields, errs], t("editor.apply"), (close) => {
		const c = cols[pickCol.selectedIndex];
		if (c.type === "select" && input.value === "") return;
		const v = c.type === "select" ? input._opts[Number(input.value)][0] : c.type === "bool" ? input.value === "1" : input.value;
		let err = null;
		change(t("editor.undo.edit"), () => {
			for (const r of rows) {
				err = c.set(r, v);
				if (err) return false;
			}
		});
		if (err) {
			errs.hidden = false;
			errs.textContent = err;
			return;
		}
		close();
	});
}

function openRecord(tab, r) {
	if (tab === "channels") {
		// a channel of a kind keeps its stand-in record (channelmodes.js syncModes), whatever the form's hidden fields hold
		formDialog(t("editor.channel_title", { name: r.name }), channelForm(S.model, t, { features: features(), record: r }), r, t, (work) => change(t("editor.undo.edit"), () => {
			Object.assign(r, work);
			syncModes(S.model);
		}));
	} else if (tab === "zones") {
		membersDialog(t("editor.zone_title", { name: r.name }), r.channels, [...S.model.channels].sort((a, b) => a.number - b.number), LIMITS.zoneChannels, t,
			(c) => `${c.number} · ${c.name}`, (list) => change(t("editor.undo.edit"), () => (r.channels = list)));
	} else if (tab === "rxLists") {
		membersDialog(t("editor.rx_list_title", { name: r.name }), r.contacts, S.model.contacts.filter((c) => c.type === "group"), LIMITS.rxListContacts, t,
			(c) => `${c.name} (${c.id})`, (list) => change(t("editor.undo.edit"), () => (r.contacts = list)));
	}
}

// --- Radio tab: the radio-wide settings, in sections ---

function bootImageField(g) {
	const current = S.model;
	const err = h("span", { class: "small ed-err", "aria-live": "polite" });
	// N2UGS: four shades only. The 16-color image's area (EEPROM image 0xB000) holds the fire tones
	const setImage = (bootImage) => change(t("editor.undo.edit"), () => {
		S.model.general = { ...S.model.general, bootImage };
	});
	const input = h("input", { id: "g-boot-image", type: "file", accept: "image/png,image/jpeg,image/webp" });
	input.addEventListener("change", async () => {
		const file = input.files[0];
		if (!file) return;
		try {
			const image = await createImageBitmap(file);
			try {
				const fit = (edge) => {
					const canvas = h("canvas", { width: edge, height: edge });
					const ctx = canvas.getContext("2d");
					const scale = edge / Math.max(image.width, image.height);
					const w = Math.max(1, Math.round(image.width * scale));
					const hgt = Math.max(1, Math.round(image.height * scale));
					ctx.drawImage(image, Math.floor((edge - w) / 2), Math.floor((edge - hgt) / 2), w, hgt);
					return ctx.getImageData(0, 0, edge, edge).data;
				};
				if (S.model === current && input.files[0] === file)
					setImage(packBootImage(fit(BOOT_IMAGE_EDGE)));
			} finally {
				image.close();
			}
		} catch {
			err.textContent = t("editor.general.boot_image_error");
			input.value = "";
		}
	});
	return h("div", { class: "form-row" }, h("label", { for: "g-boot-image" }, t("editor.general.boot_image")),
		input, g.bootImage ? button(t("editor.general.boot_image_reset"), () => setImage(null), { quiet: true }) : null,
		h("span", { class: "small muted" }, t("editor.general.boot_image_help")), err);
}

// N2UGS: the radio's MDC-1200 unit ID (settings area key 0x7E04), four hex digits; empty: none (the menu's FM roger
// MDC ID, if any, stands in)
function mdcIdField(g) {
	const input = h("input", { type: "text", value: mdcHex(g.mdcId), maxlength: 6, id: "g-mdcId", spellcheck: "false",
		placeholder: "1A2B", inputmode: "text", autocomplete: "off" });
	const err = h("span", { class: "small ed-err" });
	input.addEventListener("change", () => {
		const id = parseMdcId(input.value);
		if (id === null) {
			err.textContent = t("editor.err.mdc_unit");
			return;
		}
		err.textContent = "";
		change(t("editor.undo.edit"), () => (S.model.general = { ...S.model.general, mdcId: id || null }));
	});
	return h("div", { class: "form-row" }, h("label", { for: "g-mdcId" }, t("editor.general.mdc_id")), input,
		h("span", { class: "small muted" }, t("editor.general.mdc_id_help")), err);
}

// N2UGS: DTMF signaling (settings area key 0x7E06): the radio's ANI sent as PTT ID, the codes it listens for, the
// timing, and a request to clear a remote stun or kill on the next write
function dtmfSection() {
	const d = S.model.dtmf ?? emptyDtmf();
	const set = (patch) => change(t("editor.undo.edit"), () => (S.model.dtmf = { ...(S.model.dtmf ?? emptyDtmf()), ...patch }));
	const digits = (key, label, help) => {
		const input = h("input", { type: "text", value: d[key] ?? "", maxlength: DTMF_DIGITS, id: "dtmf-" + key,
			spellcheck: "false", autocomplete: "off", placeholder: key === "ani" ? "101" : "" });
		const err = h("span", { class: "small ed-err" });
		input.addEventListener("change", () => {
			const v = normDigits(input.value);
			if (!dtmfDigitsOk(v)) {
				err.textContent = t("editor.problem.dtmf_digits");
				return;
			}
			err.textContent = "";
			set({ [key]: v });
		});
		return h("div", { class: "form-row" }, h("label", { for: "dtmf-" + key }, label), input,
			help ? h("span", { class: "small muted" }, help) : null, err);
	};
	const ms = (key, label) => {
		const input = h("input", { type: "number", value: d[key] ?? 80, min: DTMF_MS_MIN, max: DTMF_MS_MAX, id: "dtmf-" + key });
		const err = h("span", { class: "small ed-err" });
		input.addEventListener("change", () => {
			const n = Number(input.value);
			if (!Number.isInteger(n) || n < DTMF_MS_MIN || n > DTMF_MS_MAX) {
				err.textContent = t("editor.err.range", { min: DTMF_MS_MIN, max: DTMF_MS_MAX });
				return;
			}
			err.textContent = "";
			set({ [key]: n });
		});
		return h("div", { class: "form-row" }, h("label", { for: "dtmf-" + key }, label), input, err);
	};
	const clear = button(t("editor.dtmf.clear"), () => set({ token: newClearToken(d.token) }), { quiet: true });
	return h("div", {},
		h("h3", {}, t("editor.dtmf.section")),
		h("p", { class: "small muted" }, t("editor.dtmf.intro")),
		h("div", { class: "form-grid" },
			digits("ani", t("editor.dtmf.ani"), t("editor.dtmf.ani_help")),
			ms("toneMs", t("editor.dtmf.tone_ms")),
			ms("gapMs", t("editor.dtmf.gap_ms")),
			digits("selcall", t("editor.dtmf.selcall"), t("editor.dtmf.selcall_code_help")),
			h("p", { class: "small ed-err" }, t("editor.dtmf.remote_warning")),
			digits("stun", t("editor.dtmf.stun")),
			digits("kill", t("editor.dtmf.kill")),
			digits("revive", t("editor.dtmf.revive")),
			h("div", { class: "form-row" }, h("span", {}, t("editor.dtmf.clear_label")), clear,
				h("span", { class: "small muted" }, d.token ? t("editor.dtmf.clear_set", { token: d.token.toString(16).toUpperCase() }) :
					t("editor.dtmf.clear_help")))));
}

// N2UGS: five-tone SelCall (settings area key 0x7E09): the radio's own ID and how it calls
function selcallSection() {
	const d = { ...emptySelcall(), ...S.model.selcall };
	const set = (patch) => change(t("editor.undo.edit"), () => (S.model.selcall = { ...emptySelcall(), ...S.model.selcall, ...patch }));
	const input = (key, attrs, label, help, parse) => {
		const el = h("input", { ...attrs, value: d[key], id: "selcall-" + key });
		const err = h("span", { class: "small ed-err" });
		el.addEventListener("change", () => {
			const r = parse(el.value.trim());
			err.textContent = r.err ?? "";
			if (!r.err) set({ [key]: r.v });
		});
		return h("div", { class: "form-row" }, h("label", { for: "selcall-" + key }, label), el,
			help ? h("span", { class: "small muted" }, help) : null, err);
	};
	const tones = SELCALL_TONES.includes(d.toneMs) ? SELCALL_TONES : [...SELCALL_TONES, d.toneMs].sort((a, b) => a - b);
	const tone = h("select", { id: "selcall-toneMs" }, tones.map((n) => h("option", { value: n }, `${n} ms`)));
	tone.value = String(d.toneMs);
	tone.addEventListener("change", () => set({ toneMs: Number(tone.value) }));
	return h("div", {},
		h("h3", {}, t("editor.selcall.section")),
		h("p", { class: "small muted" }, t("editor.selcall.intro")),
		h("div", { class: "form-grid" },
			input("id", { type: "text", inputmode: "numeric", maxlength: 5, spellcheck: "false", autocomplete: "off", placeholder: "12345" },
				t("editor.selcall.id"), t("editor.selcall.id_help"),
				(v) => (selcallIdOk(v) ? { v } : { err: t("editor.problem.selcall_id") })),
			h("div", { class: "form-row" }, h("label", { for: "selcall-toneMs" }, t("editor.selcall.tone")), tone,
				h("span", { class: "small muted" }, t("editor.selcall.tone_help"))),
			input("leadMs", { type: "number", min: 0, max: SELCALL_LEAD_MAX, step: 100 }, t("editor.selcall.lead"), t("editor.selcall.lead_help"),
				(v) => {
					const n = Number(v);
					return v !== "" && Number.isInteger(n) && n >= 0 && n <= SELCALL_LEAD_MAX ? { v: n } :
						{ err: t("editor.err.range", { min: 0, max: SELCALL_LEAD_MAX }) };
				})));
}

function radioTab() {
	const g = S.model.general;
	const field = (key, label, max, help, parse) => {
		const input = h("input", { type: "text", value: g[key] ?? "", maxlength: max, id: "g-" + key, spellcheck: "false" });
		const err = h("span", { class: "small ed-err" });
		input.addEventListener("change", () => {
			const res = parse(input.value);
			if (res.error) {
				err.textContent = res.error;
				return;
			}
			err.textContent = "";
			change(t("editor.undo.edit"), () => (S.model.general = { ...S.model.general, [key]: res.value }));
		});
		return h("div", { class: "form-row" }, h("label", { for: "g-" + key }, label), input, help ? h("span", { class: "small muted" }, help) : null, err);
	};
	const text = (max) => (v) => (v.length > max ? { error: t("editor.err.too_long", { max }) } : { value: v });
	const num = (lo, hi) => (v) => {
		const n = Number(v.trim() || 0);
		return Number.isInteger(n) && n >= lo && n <= hi ? { value: n } : { error: t("editor.err.range", { min: lo, max: hi }) };
	};
	// a number kept as a key of the settings area (kv.js KEYS): the row gives its range, empty is an absent key
	const areaKey = (name) => (v) => parseAreaKey(KEYS.find((row) => row.name === name), v, t);
	// a bool kept as a key of the settings area: Not set (an absent key, the radio keeps its own), On or Off
	const onOff = (key, label) => {
		const sel = h("select", { id: "g-" + key },
			h("option", { value: "" }, t("editor.general.not_set")),
			h("option", { value: "1" }, t("editor.general.on")),
			h("option", { value: "0" }, t("editor.general.off")));
		sel.value = g[key] == null ? "" : g[key] ? "1" : "0";
		sel.addEventListener("change", () => change(t("editor.undo.edit"),
			() => (S.model.general = { ...S.model.general, [key]: sel.value === "" ? null : sel.value === "1" })));
		return h("div", { class: "form-row" }, h("label", { for: "g-" + key }, label), sel,
			h("span", { class: "small muted" }, t("editor.general.tone_help")));
	};
	// one section: a heading and its fields in a grid
	const section = (title, ...children) => h("div", {},
		h("h3", {}, title), h("div", { class: "form-grid" }, ...children));
	// the boot screen as the radio shows it, drawn from the model on every render: refresh() rebuilds the tab
	// after each change, so an edited boot line shows in the preview at once
	const preview = h("canvas", { width: BOOT_PREVIEW_WIDTH, height: BOOT_PREVIEW_HEIGHT,
		style: "display: block; width: 100%; max-width: 220px; height: auto;",
		role: "img", "aria-label": t("editor.general.boot_preview") }, t("editor.general.boot_preview"));
	const pctx = preview.getContext("2d");
	if (pctx) {
		drawBootPreview(pctx, { line1: g.bootLine1 ?? "", line2: g.bootLine2 ?? "",
			model: S.conn?.radio?.name ?? "DM-32UV", version: S.conn?.probe?.git ?? "",
			photoLabel: t("editor.general.boot_preview_photo"), bootImage: g.bootImage, splash: g.splash });
	}
	const modeRows = modeSettingsPart(api(), features());
	const keyRows = keyringPart(api(), features());
	const parts = [
		h("div", { class: "ed-radio-form" },
			section(t("editor.general.section_identity"),
				field("dmrId", t("editor.general.dmr_id"), 8, t("editor.general.dmr_id_help"), num(0, 0xFFFFFF)),
				field("radioName", t("editor.general.radio_name"), LIMITS.radioName, t("editor.general.radio_name_help"), text(LIMITS.radioName)),
				mdcIdField(g)),
			section(t("editor.general.section_boot"),
				field("bootLine1", t("editor.general.boot1"), LIMITS.bootText, null, text(LIMITS.bootText)),
				field("bootLine2", t("editor.general.boot2"), LIMITS.bootText, null, text(LIMITS.bootText)),
				bootImageField(g),
				h("div", { class: "form-note" },
					h("p", { class: "small muted" }, t("editor.general.boot_preview")),
					preview,
					g.bootImage ? null : h("p", { class: "small muted" }, t("editor.general.boot_preview_note")))),
			section(t("editor.general.section_times"),
				field("groupHang", t("editor.general.group_hang"), 3, t("editor.general.hang_help"), num(0, 255)),
				field("privateHang", t("editor.general.private_hang"), 3, t("editor.general.hang_help"), num(0, 255))),
			h("p", { class: "small muted" }, t("editor.general.on_radio_display_help"), " ",
				h("a", { href: "https://www.flashmydm32.com/guides/dm-32uv-dual-watch-dual-vfo/", target: "_blank", rel: "noopener" }, t("editor.general.dual_guide"))),
			section(t("editor.general.section_audio"),
				onOff("callEndTone", t("editor.general.call_end_tone")),
				onOff("totWarnTone", t("editor.general.tot_warn_tone")),
				onOff("batteryTone", t("editor.general.battery_tone")),
				onOff("txDenyTone", t("editor.general.tx_deny_tone"))),
			signalingTones(g),
			dtmfSection(),
			selcallSection(),
			section(t("editor.general.section_network"),
				field("arsServer", t("editor.general.ars_server"), 8, t("editor.general.ars_server_help"), areaKey("arsServer")),
				field("ipGateway", t("editor.general.ip_gateway"), 8, t("editor.general.ip_gateway_help"), areaKey("ipGateway"))),
			...(modeRows.length ? [section(t("editor.general.section_modes"), ...modeRows)] : []),
			...(keyRows.length ? [h("div", {}, ...keyRows)] : [])),
		// RadioWorks (W2WFP): PTT delay, keys, home screen, display styles, night mode, NXDN alias, audio
		h("div", { class: "ed-radio-form w2-radio" },
			section(t("editor.w2.section"),
				field("pttDelay", t("editor.w2.ptt_delay"), 4, t("editor.w2.ptt_delay_help"), areaKey("pttDelay"))),
			...w2RadioPart({ g, S, t, h, change, field })),
	];
	if (S.conn) {
		const p = S.conn.probe;
		parts.push(h("h3", {}, t("editor.connected_radio")), h("dl", { class: "specs" },
			h("dt", {}, t("editor.radio_model")), h("dd", {}, S.conn.radio.name),
			h("dt", {}, t("editor.firmware")), h("dd", {}, p?.git || "?")));
	}
	return h("div", {}, ...parts);
}

// --- Signaling tone roll and preview ---

// The chain as a pitch against time: a bar a step, as wide as it lasts on a fixed axis of SIG_MS_MAX and as high as its
// frequency (0 to SIG_HZ_MAX). A pause is a tick on the baseline. Steps after the first of 0 ms are not drawn; what is
// past the limit is marked. Numbers only, so it is safe to set as markup
function signalingTones(general) {
	const cards = RECORD_KEYS.map((row) => {
		const current = general[row.name];
		const tone = structuredClone(current ?? { dmr: 0, fm: 0,
			hz: Array(SIG_STEPS).fill(0), ms: Array(SIG_STEPS).fill(0) });
		const put = (value) => change(t("editor.undo.edit"), () => {
			S.model.general = { ...S.model.general, [row.name]: value };
		});
		const title = t(`editor.sig.${row.name.slice(3).toLowerCase()}`);
		const summary = h("span", { class: "small muted sig-summary" });
		const graphic = h("div", { class: "sig-track", "aria-hidden": "true" });
		const help = h("p", { class: "small", "aria-live": "polite" });
		const apply = button(t("editor.sig.apply"), () => put(tone));
		const preview = button(t("editor.sig.play"), () => playSignalingTone(tone, row), { quiet: true });
		const reset = button(t("editor.sig.reset"), () => put(null), { quiet: true });
		reset.disabled = current == null;
		const outputs = ["dmr", "fm"].map((key) => {
			const id = `g-${row.name}-${key}`;
			const air = key === "dmr" ? row.air : row.fmAir;
			const field = h("select", { id }, ...Array.from({ length: air ? 5 : 3 }, (_, value) =>
				h("option", { value: String(value) }, t(`editor.sig.out.${value}`))));
			field.value = String(tone[key]);
			field.addEventListener("change", () => { tone[key] = Number(field.value); update(); });
			return h("div", { class: "form-row" }, h("label", { for: id }, t(`editor.sig.${key}`)), field);
		});
		const steps = Array.from({ length: SIG_STEPS }, (_, i) => {
			const input = (key, max, increment) => {
				const field = h("input", { type: "number", min: 0, max, step: increment, required: true,
					value: tone[key][i], inputmode: "numeric",
					"aria-label": `${t("editor.sig.step", { n: i + 1 })} · ${t(`editor.sig.${key}`)}` });
				field.addEventListener("input", () => {
					tone[key][i] = field.valueAsNumber;
					field.setAttribute("aria-invalid", String(!field.validity.valid));
					update();
				});
				return h("td", {}, field);
			};
			return h("tr", {}, h("th", { scope: "row" }, String(i + 1)),
				input("hz", SIG_HZ_MAX, SIG_HZ_UNIT), input("ms", SIG_MS_MAX, 10));
		});
		function update() {
			const end = tone.ms.indexOf(0);
			const active = end < 0 ? SIG_STEPS : end;
			const total = tone.ms.slice(0, active).reduce((sum, n) => sum + n, 0);
			const valid = recordValid(row, tone) && total <= SIG_MS_MAX;
			apply.disabled = !valid || sameRecord(current, tone) ||
				(current == null && tone.dmr === 0 && tone.fm === 0 && !tone.hz.some(Boolean) && !tone.ms.some(Boolean));
			preview.disabled = !valid;
			steps.forEach((tr, i) => tr.classList.toggle("sig-dim", i > active));
			help.classList.toggle("ed-err", !valid);
			help.textContent = !valid ? t("editor.problem.sig_range") :
				total === 0 ? t("editor.sig.empty") : t("editor.sig.total", { ms: total, max: SIG_MS_MAX });
			graphic.replaceChildren(...tone.ms.slice(0, active).map((ms, i) =>
				h("span", { class: tone.hz[i] === 0 ? "sig-pause" : "", style:
					`width:${ms / SIG_MS_MAX * 100}%;height:${Math.max(8, tone.hz[i] / SIG_HZ_MAX * 100)}%` })));
		}
		summary.textContent = t(current == null ? "editor.general.not_set" : "editor.sig.saved");
		update();
		return h("details", { class: "sig-card", open: current != null },
			h("summary", {}, h("strong", {}, title), summary),
			h("div", { class: "sig-body" }, h("div", { class: "sig-controls" }, ...outputs, graphic, help,
				h("div", { class: "sig-actions" }, preview, reset, apply)),
				h("table", { class: "sig-steps" },
					h("thead", {}, h("tr", {}, ...["step_col", "hz", "ms"].map((key) =>
						h("th", { scope: "col" }, t(`editor.sig.${key}`))))),
					h("tbody", {}, ...steps))));
	});
	return h("section", { class: "sig-section" }, h("h3", {}, t("editor.sig.title")),
		h("p", { class: "small muted" }, t("editor.sig.help")),
		S.conn && !features().split(",").includes("SIG_TONES") ?
			h("p", { class: "small muted" }, t("editor.sig.firmware")) : null,
		...cards);
}

let signalingAudio;
async function playSignalingTone(tone, row) {
	const Audio = window.AudioContext || window.webkitAudioContext;
	if (!Audio) return say(t("editor.sig.no_audio"), "bad");
	try {
		signalingAudio ??= new Audio();
		const ctx = signalingAudio;
		await ctx.resume();
		let at = ctx.currentTime + 0.025;
		const fallback = row.name === "sigBegin" ? [[1600, 50], [0, 40], [1600, 50]] :
			[[1200, 50], [0, 30], [900, 70]];
		const sequence = tone.ms[0] === 0 ? fallback : tone.ms.map((ms, i) => [tone.hz[i], ms]);
		for (const [hz, ms] of sequence) {
			if (ms === 0) break;
			const end = at + ms / 1000;
			if (hz !== 0) {
				const oscillator = ctx.createOscillator();
				const gain = ctx.createGain();
				oscillator.frequency.value = hz;
				gain.gain.setValueAtTime(0, at);
				gain.gain.linearRampToValueAtTime(0.18, at + 0.002);
				gain.gain.setValueAtTime(0.18, end - 0.002);
				gain.gain.linearRampToValueAtTime(0, end);
				oscillator.connect(gain).connect(ctx.destination);
				oscillator.start(at);
				oscillator.stop(end);
			}
			at = end;
		}
	} catch {
		say(t("editor.sig.no_audio"), "bad");
	}
}

// --- Problems tab ---

function problemsTab(p) {
	if (!p.length) return notice(t("editor.problems.none"), "ok");
	const rows = p.map((x) => {
		const what = x.item ? (x.item.number ? `${t(`editor.tab.${x.table}`)} ${x.item.number} · ${x.item.name}` : `${t(`editor.tab.${x.table}`)} · ${x.item.name}`) : t(`editor.tab.${x.table === "general" ? "radio" : x.table}`);
		const go = x.item ? button(t("editor.problems.show"), () => {
			show(x.table);
			S.grid?.g.focusRow(x.item);
		}, { quiet: true }) : button(t("editor.problems.show"), () => show(x.table === "general" ? "radio" : x.table), { quiet: true });
		const actions = [go];
		if (x.table === "channels" && x.code === "duplicate") {
			const label = t("editor.problems.unique");
			actions.push(button(label, () => change(label, () => {
				const names = new Set(S.model.channels.map((c) => c.name));
				let candidate, n = 2;
				do {
					const suffix = " " + n++;
					candidate = x.item.name.slice(0, LIMITS.name - suffix.length) + suffix;
				} while (names.has(candidate));
				x.item.name = candidate;
			}), { quiet: true }));
		}
		return h("tr", {}, h("td", {}, h("span", { class: `badge ${x.level === "error" ? "badge-bad" : "badge-testing"}` }, t(`editor.level.${x.level}`))),
			h("td", {}, what), h("td", {}, t(`editor.problem.${x.code}`, { ...x.params, field: x.field ? t(`editor.field.${x.field}`) : "" })), h("td", {}, ...actions));
	});
	return h("div", { class: "table-wrap" }, h("table", { class: "data" }, h("tbody", {}, ...rows)));
}

// --- Files ---

function chooseStockAes(plan) {
	return new Promise((done) => {
		let result = null;
		const inputs = plan.rows.map(({ slot, name, channels }) => {
			const id = `stock-aes-${slot}`;
			const entry = h("input", { id, type: "text", inputmode: "numeric", maxlength: "3", autocomplete: "off",
				"aria-label": t("editor.stock_aes.id", { slot }) });
			const row = h("div", { class: "form-row" }, h("label", { for: id }, t("editor.stock_aes.row", { slot, name, channels })), entry);
			return { slot, entry, row };
		});
		const error = h("p", { class: "ed-err", "aria-live": "polite" });
		dialog(t("editor.stock_aes.title"), [h("p", {}, t("editor.stock_aes.help")), ...inputs.map((x) => x.row), error],
			t("editor.stock_aes.apply"), (close) => {
				const chosen = plan.apply(new Map(inputs.map(({ slot, entry }) => [slot, entry.value])));
				if (chosen.error || !chosen.keys) {
					error.textContent = t(`editor.stock_aes.${chosen.error || "none"}`);
					return;
				}
				result = chosen;
				close();
			}, () => done(result), { cancel: t("editor.stock_aes.skip") });
	});
}

async function openPicked(name, bytes) {
	try {
		const f = await openFile(name, bytes);
		if (f.kind === "image") {
			load(decode(f.image), name.replace(/\.[^.]+$/, ""));
			say(t("editor.opened", { name }), "ok");
		} else if (f.kind === "converted") {
			// another firmware's codeplug (a stock radio's backup, say): converted, never shown as raw bytes
			const migrated = f.stockAes ? await chooseStockAes(f.stockAes) : null;
			if (migrated) {
				const locked = f.notes.find((x) => x.code === "stock_aes_rx_only");
				if (locked) locked.n -= migrated.channels;
				f.notes = f.notes.filter((x) => x.n > 0);
			}
			load(migrated ? f.model : decode(f.image), name.replace(/\.[^.]+$/, ""), { stockAes: migrated !== null });
			const c = f.counts;
			diag.note("codeplug converted", { from: f.from, ...c, notes: f.notes });
			const summary = t("editor.converted", { name, format: t(`editor.format.${f.from}`), channels: c.channels, zones: c.zones,
				contacts: c.contacts, rxLists: c.rxLists });
			say(migrated ? `${summary} ${t("editor.stock_aes.imported", { n: migrated.keys })}` : summary, f.notes.length ? "warn" : "ok");
			if (f.notes.length) {
				dialog(t("editor.converted_left_out"), [h("ul", {}, ...f.notes.map((x) => h("li", {}, t(`editor.qdmr.note.${x.code}`, { n: x.n }))))],
					null, null, () => {}, { cancel: t("editor.close") });
			}
		} else if (f.kind === "foreign") {
			diag.note("codeplug not readable", { format: f.format, size: bytes.length });
			say(f.format === "tyt-uv380-rdt" ? t("editor.err.foreign_rdt") : t("editor.err.foreign", { format: t(`editor.format.${f.format}`) }), "bad");
		} else {
			const handled = await extensions.openText(f, name, api());
			if (!handled) say(t("editor.err.unknown_file", { name }), "bad");
		}
	} catch (e) {
		const rec = diag.error("open file", e, { name, size: bytes?.length });
		say(e instanceof FileError ? t(`editor.err.${e.code}`, { name }) : t("editor.err.open_failed", { error: e.message }), "bad", { report: rec });
	}
}

function saveFile(kind) {
	const errors = problems().filter((p) => p.level === "error");
	if (errors.length) return say(t("editor.err.fix_first", { n: errors.length }), "bad");
	const img = encode(S.model);
	withoutSecrets(img.bytes);
	saveImage(kind, img);
}

function saveImage(kind, img) {
	if (kind === "tftp") {
		download("codeplug.bin", tftpBytes(img, iddbEnd(S.conn?.radio)));
		say(t("editor.saved_tftp"), "info", { offerSupport: true });
		return;
	}
	download(`${datedName(S.fileName)}.bin`, saveBytes(img));
	say(t("support.saved"), "ok", { offerSupport: true });
	S.dirty = false;
	refresh();
	draftSoon();
}

function newCodeplug() {
	const go = () => {
		load(empty(), "codeplug");
		clearDraft();
	};
	if (S.dirty) confirmDialog(t("editor.new_confirm"), t("editor.new"), go);
	else go();
}

// --- Radio ---

async function connect() {
	// a connection whose port went away (a radio unplugged, or restarted after a write) is made again: kept, every
	// later read or write went to nothing and failed with no answer
	if (S.conn?.transport.lost) {
		diag.note("radio connection lost: connecting again");
		await dropConnection();
	}
	if (S.conn) return S.conn;
	let stream, cable = false;
	if (S.sim) {
		// #sim-compact: firmware that reads a format C ID database; &release=vYY.M: a radio that runs that release;
		// &git_time=N: a build of a commit from that time (Unix seconds)
		const hash = location.hash;
		S.fake = S.fake || new FakeCpsRadio({ board: "DM-32UV", image: CodeplugImage.blank().bytes, foreign: hash === "#sim-foreign",
			// #sim-map (N2UGS): firmware with the APRS Map, and the flash up to the image's end where it lives
			...(hash.startsWith("#sim-map") ? { base: 0x700000, end: 0xF00000 } : {}),
			// #sim-modes: firmware that runs every channel mode the editor knows (modes.js)
			features: hash.startsWith("#sim-compact") ? "FM,DMR,SPLASH_COLOR,IDDB_COMPACT,SIG_TONES" : hash.startsWith("#sim-map") ? "FM,DMR,SIG_TONES,APRS_MAP" : hash.startsWith("#sim-modes") ? "FM,DMR,SPLASH_COLOR,DMR_TRUNK,P25,P25_TRUNK,NXDN,SIG_TONES" : "FM,DMR,SPLASH_COLOR,SIG_TONES", release: hash.match(/[#&]release=([\w.]+)/)?.[1],
			gitTime: Number(hash.match(/[#&]git_time=(\d+)/)?.[1]) || 0 });
		stream = S.fake.stream();
	} else {
		if (!serialSupported()) throw new TransportError("no_serial");
		// one chooser for both links: the radio's own USB port, or a programming cable, told apart by the port's USB ID.
		// A port granted before where N2UGS Firmware answers needs no chooser. A radio in USB network mode is asked for
		// its serial port first, where WebUSB reaches it (netmode.js); it goes back when it restarts. The wait is short:
		// the chooser below must still open in this click
		await toSerial({ http: false, ms: CLICK_WAIT_MS });
		const known = await knownRadioPort([N2UGS_USB, ...CABLES]);
		let port = known?.port;
		if (!port) {
			try {
				port = await serialApi().requestPort({ filters: [N2UGS_USB, ...CABLES] });
			} catch (e) {
				if (e?.name !== "NotFoundError") throw e;
				say(t("editor.connect.none"), "warn");
				// the message says a radio in network mode isn't listed: the radio's own page switches it where
				// WebUSB couldn't (netmode.js). A tab, so from a click
				const go = button(t("flash.net.switch"), async () => {
					go.disabled = true;
					const r = await toSerial();
					say(t(r.back ? "flash.net.switched" : "flash.net.switch_unseen"), r.back ? "info" : "warn");
				});
				messages.firstChild?.append(h("p", {}, go), h("p", { class: "small" }, t("flash.net.not_secure")));
				return null;
			}
		}
		const info = port.getInfo?.() || {};
		cable = !(info.usbVendorId === N2UGS_USB.usbVendorId && info.usbProductId === N2UGS_USB.usbProductId);
		diag.note(known ? "port known" : "port chosen", { cable, ...info });
		stream = known?.stream || await SerialStream.open(port);
	}
	const tr = new CpsSerial(stream, { cable });
	try {
		const { radio, probe } = await tr.identify(S.radios);
		diag.note("radio found", { radio: radio.id, board: probe.board, git: probe.git, features: probe.features });
		// dbKnown: the radio's ID database is the model's (read or written since the model was loaded)
		S.conn = { transport: tr, radio: sizedRadio(tr), probe, image: null, uid: null, cable, dbKnown: false };
		return S.conn;
	} catch (e) {
		await tr.close();
		throw e;
	}
}

// The radio as radios.json has it, its codeplug's room cut to what this one says it has (transport.js end), so the ID
// database is sized for it
function sizedRadio(tr) {
	const r = tr.radio, cp = r.codeplug;
	return tr.end < cp.end - cp.base ? { ...r, codeplug: { ...cp, end: cp.base + tr.end } } : r;
}

function radioError(e) {
	if (e instanceof TransportError) {
		const p = { ...e.params };
		if (typeof p.addr === "number") p.addr = `0x${p.addr.toString(16).toUpperCase()}`;
		return t(`editor.radio_err.${e.code}`, p);
	}
	if (e instanceof FastError && e.status === "no answer") return t("editor.radio_err.no_answer");
	if (e?.name === "NotFoundError" && !/disconnect/i.test(e.message || "")) return null;	// the user closed the port chooser
	// the browser's own serial errors (a port another program holds, a radio unplugged): what to do, then its words
	const key = browserErrorKey(e);
	if (key) return `${t(key)} (${e.message})`;
	return t("editor.radio_err.other", { error: e?.message || String(e) });
}

// A failure with a radio: into the log and the console with what was being done, then shown with the way to report it
async function fail(stage, e) {
	const rec = diag.error(stage, e);
	await dropConnection();
	const msg = radioError(e);
	if (msg) say(msg, "bad", { report: rec });
}

// A radio fresh from its original firmware may still hold that firmware's data where N2UGS Firmware keeps its settings: it then
// refuses every write (settings-store.md 5). Offer to prepare it; true when the radio can take the write
async function ensureStorage(c) {
	if (c.storage?.region === "ours") return true;
	c.storage = await c.transport.storage();
	diag.note("storage region", c.storage);
	if (c.storage?.region !== "foreign") return true;
	const go = await new Promise((resolve) => {
		let ok = false;
		dialog(t("editor.storage.title"), [h("p", {}, t("editor.storage.text", { radio: c.radio.name })), h("p", {}, t("editor.storage.text2"))],
			t("editor.storage.prepare"), (close) => { ok = true; close(); }, () => resolve(ok));
	});
	if (!go) return false;
	const done = await withProgress(t("editor.storage.preparing", { radio: c.radio.name }), async (bar) => {
		bar.set(0, 1);
		return c.transport.claimStorage();
	});
	diag.note("storage claim", { done });
	if (!done) throw new TransportError("storage_claim_failed");
	c.storage = { region: "ours" };
	say(t("editor.storage.done", { radio: c.radio.name }), "ok");
	c.prepared = true;	// said again with the write's outcome, which replaces this message
	return true;
}

async function withProgress(title, fn) {
	const bar = progressBar();
	const ctrl = new AbortController();
	const d = dialog(title, [bar.el], null, null, () => ctrl.abort(), { cancel: t("editor.stop") });
	try {
		return await fn(bar, ctrl.signal);
	} finally {
		d.close();
	}
}

// One radio operation at a time. Connecting shows no dialog while it probes (up to 2 s), so a second click on Read
// started a second connection to the same port: it failed with "The port is already open", and its failure dropped
// the first connection too
let radioBusy = false;
async function exclusive(fn) {
	if (radioBusy) return diag.note("radio busy: click ignored");
	radioBusy = true;
	try {
		return await fn();
	} finally {
		radioBusy = false;
	}
}

// The radio on the line now. A write sends only the bytes that differ from c.image, so c.image must be this radio's:
// a programming cable stays open while one radio is swapped for the next, and the bytes the last one had are not the
// new one's. A different chip UID, or none (firmware that doesn't say), drops c.image and the write reads first
async function onLine(c) {
	const uid = await c.transport.who(S.radios);
	c.radio = sizedRadio(c.transport);
	if (c.image && (!uid || uid !== c.uid)) {
		diag.note("radio changed: read before write", { was: c.uid, now: uid });
		c.image = null;
		c.dbKnown = false;
	}
	c.uid = uid;
}

// The offer to convert a format N database to C, after a read: at most once in 12 hours for each radio model,
// whatever the answer (a converted database isn't offered again anyway)
const CONVERT_QUIET = 12 * 3600 * 1000;

function convertDue(radio) {
	const key = `rfoundry-editor-iddb-convert:${radio}`;
	try {
		if (Date.now() - Number(localStorage.getItem(key) || 0) < CONVERT_QUIET) return false;
		localStorage.setItem(key, String(Date.now()));
	} catch { /* without storage the offer comes after every read */ }
	return true;
}

// A read of the ID database expected to take this long or longer (seconds) is offered, not made
const IDDB_ASK = 20;

function askIddb(c, db, bytes, seconds) {
	return new Promise((done) => {
		let yes = false;
		dialog(t("editor.iddb_read.title"), [h("p", {}, t("editor.iddb_read.text", { radio: c.radio.name, n: db.count,
			size: kb(bytes), time: duration(seconds) })), h("p", {}, t("editor.iddb_read.skip_help"))],
		t("editor.iddb_read.read"), (close) => {
			yes = true;
			close();
		}, () => done(yes), { cancel: t("editor.iddb_read.skip") });
	});
}

const kb = (n) => n >= 1e6 ? `${(n / 1048576).toFixed(1)} MB` : `${Math.ceil(n / 1024)} KB`;

function duration(s) {
	return s < 90 ? t("editor.about_seconds", { n: Math.ceil(s / 5) * 5 }) : t("editor.about_minutes", { n: Math.round(s / 60) });
}

// The ID database a read skipped, read now into the codeplug (the DMR ID Database tab's button)
// The radio on the line holds the codeplug last read from it (img): its regions read again and compared
async function sameCodeplug(c, img) {
	const now = await withProgress(t("editor.reading", { radio: c.radio.name }), (bar, signal) =>
		c.transport.read({ iddb: false, signal, cache: img, progress: (n, total) => bar.set(n, total) }));
	const at = (x, a, b) => x.bytes.subarray(a, Math.min(b, x.bytes.length));
	return EDITOR_REGIONS.every(([a, b]) => equal(at(now, a, b), at(img, a, b)));
}

async function authorizeRead(c) {
	if (c.transport.probe.version?.cps_read_pin !== "1") return true;
	const pin = await new Promise((resolve) => {
		let digits = null;
		const input = h("input", { id: "read-pin", type: "password", inputmode: "numeric", maxlength: "6",
			autocomplete: "off", pattern: "[0-9]{6}", required: true });
		const d = dialog(t("editor.pin.title"), [h("label", { for: "read-pin" }, t("editor.pin.label")), input],
			t("editor.read"), (close) => {
				if (!input.reportValidity()) return;
				digits = new TextEncoder().encode(input.value);
				input.value = "";
				close();
			}, () => { input.value = ""; resolve(digits); });
		input.addEventListener("keydown", (e) => {
			if (e.key === "Enter") { e.preventDefault(); d.querySelector(".confirm-actions button:last-child").click(); }
		});
		input.focus();
	});
	if (!pin) return false;
	try { await c.transport.beginProtectedRead(pin); }
	catch (e) { pin.fill(0); throw e; }
	return true;
}

function readSkippedIddb() {
	return exclusive(async () => {
		const c = S.conn;
		try {
			if (!c?.image || !S.iddbSkipped || S.iddbChanged) return;
			const [was, known] = [c.image, c.dbKnown];
			await onLine(c);
			if (!await authorizeRead(c)) return;
			// firmware that doesn't give its chip UID: the codeplug read again (with the fast protocol only the blocks that
			// changed move) and unchanged is the same radio
			if (!c.image && !c.uid && await sameCodeplug(c, was)) {
				c.image = was;
				c.dbKnown = known;
			}
			if (!c.image) return say(t("editor.iddb_read.swapped"), "warn");
			// the header from the radio, not from c.image: a write since the read left the model's erased header there
			const img = await withProgress(t("editor.reading_iddb", { radio: c.radio.name }), async (bar, signal) =>
				c.transport.readIddb(await c.transport.readIddbHeader({ signal }), { signal, cache: c.image,
					progress: (n, total) => bar.set(n, total) }));
			// the database's bytes into the codeplug being edited (its other edits kept) and into the radio's as last read
			if (dbHeader(img.bytes)) {
				for (const [a, b] of iddbRanges(img)) {
					for (const dst of [S.model.base, c.image]) {
						dst.ensure(b);
						dst.bytes.set(img.bytes.subarray(a, b), a);
					}
				}
			}
			S.model.iddb = dbHeader(S.model.base.bytes);
			c.dbKnown = true;
			S.iddbSkipped = null;
			diag.note("iddb read", { bytes: img.bytes.length });
			refresh();
			draftSoon();
		} catch (e) {
			await fail("read ID database", e);
		} finally {
			S.conn?.transport.endProtectedRead();
		}
	});
}

async function readRadio() {
	const go = () => exclusive(async () => {
		try {
			const c = await connect();
			if (!c) return;
			await onLine(c);
			if (!await authorizeRead(c)) return;
			// the ID database can be megabytes: its header first, and a long read of it offered, not made. Then one read
			// (one progress bar) of the codeplug and, when wanted, the database
			const cached = !!c.image && c.dbKnown;
			const head = await c.transport.readIddbHeader();
			const db = dbHeader(head.bytes);
			const dbBytes = c.transport.iddbBytes(head);
			const rate = c.rate || (c.cable ? 9000 : 30000);
			const seconds = cached ? 0 : Math.ceil(dbBytes / rate);
			const readDb = dbBytes > 0 && (seconds < IDDB_ASK || await askIddb(c, db, dbBytes, seconds));
			const t0 = performance.now(), moved = c.transport.moved;
			// the header just read serves as the cache for its own block on a first read
			const img = await withProgress(t("editor.reading", { radio: c.radio.name }), (bar, signal) =>
				c.transport.read({ iddb: readDb, signal, cache: c.image || head, progress: (n, total) => bar.set(n, total) }));
			// how fast this radio and cable read, for the next estimate (a read from the cache says nothing): by the bytes
			// that crossed the link, not the progress, which also counts blank blocks the fast protocol skips. A read of a
			// few blocks is mostly round trips: too few to tell
			const took = c.transport.moved - moved;
			if (!c.image && took >= 65536) c.rate = took / Math.max(0.25, (performance.now() - t0) / 1000);
			diag.note("read done", { bytes: img.bytes.length, iddb: readDb, dbBytes, seconds });
			c.image = img.clone();
			if (db && !readDb) {
				// the model without the database (its header erased): a write leaves the radio's as it is
				img.bytes.fill(0xFF, IDDB_HEADER[0], IDDB_HEADER[1]);
			}
			load(decode(img), `${c.radio.id}-codeplug`, { fromRadio: true });
			c.dbKnown = !db || readDb;
			S.iddbSkipped = db && !readDb ? { count: db.count, bytes: dbBytes, seconds } : null;
			if (S.iddbSkipped) refresh();
			say(t("editor.read_done", { radio: c.radio.name, channels: S.model.channels.length, contacts: S.model.contacts.length }), "ok", { offerSupport: true });
			// the database's format against what this radio's firmware reads (iddb-compact.md 6)
			const fmt = S.model.iddb?.format;
			if (fmt === "C" && !c.transport.compact) {
				S.iddbChanged = true;
				say(t("editor.iddb.old_radio_reads_none"), "warn");
			} else if (fmt === "N" && c.transport.compact && convertDue(c.radio.id)) {
				confirmDialog(t("editor.iddb.upgrade", { radio: c.radio.name }), t("editor.iddb.convert"), upgradeIddb,
					{ onClose: () => offerUpdate(c) });
				return;
			}
			offerUpdate(c);
		} catch (e) {
			await fail("read codeplug", e);
		} finally {
			S.conn?.transport.endProtectedRead();
		}
	});
	if (S.dirty) confirmDialog(t("editor.read_confirm"), t("editor.read"), go);
	else go();
}

// Features a newer release may add that change what the editor can do with the radio, with what each gains
const UPDATE_GAINS = ["CPS_FAST", "IDDB_COMPACT", "DMR_TRUNK", "P25", "P25_TRUNK", "NXDN", "YSF", "M17", "DSTAR"];
let releaseList = null;

// After a read: a newer release for this radio (releases.json, updateFor), offered once per tab for each radio, running
// build and release
async function offerUpdate(c) {
	const v = c.transport.probe?.version || {};
	const gitTime = Number(v.git_time) || 0;
	if (!v.release && !gitTime) return;
	if (!releaseList) {
		try {
			releaseList = (await (await fetch(`${ROOT}data/releases.json`)).json()).releases || [];
		} catch {
			return;
		}
	}
	const rel = updateFor(releaseList, c.radio.id, v.release, gitTime);
	if (!rel) return;
	// a release by its name, any other build by its commit and that commit's date
	const running = v.release || t("editor.update.build", { git: v.git, date: fmtDate(new Date(gitTime * 1000), { dateStyle: "medium" }) });
	const key = `rfoundry-editor-update:${c.radio.id}:${v.release || v.git}:${rel.version}`;
	try {
		if (sessionStorage.getItem(key)) return;
		sessionStorage.setItem(key, "1");
	} catch { /* without storage the offer comes after every read */ }
	const has = String(c.transport.probe.features || "").split(",");
	const gains = UPDATE_GAINS.filter((f) => String(rel.features || "").split(",").includes(f) && !has.includes(f));
	diag.note("update offered", { running: v.release || v.git, release: rel.version, gains });
	const body = [h("p", {}, t("editor.update.text", { radio: c.radio.name, version: rel.version, running }))];
	if (gains.length) body.push(h("p", {}, t("editor.update.gains")), h("ul", {}, ...gains.map((f) => h("li", {}, t(`editor.update.gain.${f}`)))));
	dialog(t("editor.update.title"), body, t("editor.update.go"), async (close) => {
		// the flasher's tab needs the port: this one lets go of it (opened first, in the click, so no popup blocker stops it)
		window.open(`${HOME}flash/index.html#update`, "_blank", "noopener");
		close();
		if (S.conn === c) await dropConnection();
	}, () => {}, { cancel: t("editor.update.later") });
}

function writeRadio() {
	return exclusive(planWrite);
}

async function planWrite() {
	const errors = problems().filter((p) => p.level === "error");
	if (errors.length) {
		say(t("editor.err.fix_first", { n: errors.length }), "bad");
		return show("problems");
	}
	let stage = "connect";
	try {
		const c = await connect();
		if (!c) return;
		await c.transport.identify(S.radios);
		if (c.transport.probe.version?.programming_locked === "1") throw new TransportError("programming_locked");
		stage = "prepare radio";
		if (!await ensureStorage(c)) return;
		stage = "encode codeplug";
		const file = encode(S.model);
		stage = "check radio";
		await onLine(c);
		if (!c.image) {
			stage = "read before write";
			c.image = await withProgress(t("editor.comparing", { radio: c.radio.name }), (bar, signal) =>
				c.transport.read({ iddb: false, signal, progress: (n, total) => bar.set(n, total) }));
		}
		// the ID database goes when it was edited, or when this radio's may differ: a file or draft opened since, or
		// another radio on the cable. The fast protocol then sends only its blocks that differ
		const iddb = S.iddbChanged || (!!dbHeader(file.bytes) && !c.dbKnown) || mdcIddbChanged(S.model);	// N2UGS: MDC unit names live there
		// a compact database to a radio that reads only format N goes as format N (iddb-compact.md 6)
		let older = null;
		if (iddb && dbHeader(file.bytes)?.format === "C" && !c.transport.compact) older = convertDb(file, "N", { end: Math.min(c.transport.end, iddbEnd(c.radio)) });	// N2UGS: below the APRS Map
		stage = "plan write";
		// the same codeplug with this radio's own name, ID and boot text kept, and what each would send
		// (compared byte for byte: two plans can send the same number of bytes. The second is planned only when there
		// is something to keep: each plan is a pass over every block's CRC)
		if (S.stockAes) {
			const problem = stockAesAreaForWrite(file.bytes, c.image.bytes, S.model.base?.bytes);
			if (problem) return say(t(`editor.stock_aes.${problem.code}`, { id: problem.id }), "bad");
		} else {
			// An opened file is not a snapshot of the target radio. Its live standalone mode tags must travel with its channel records.
			const forceKeys = S.fromRadio ? [] : S.model.channels.filter((ch) => ch.kind && ch.number && ch.system == null)
				.map((ch) => MODE_KEY.tag + ch.number - 1);
			// (N2UGS fork) and so is its settings area: a file goes with its own keys (trunk systems, the MDC zone table),
			// not the radio's. Only a codeplug read from this radio merges onto the radio's area
			areaForWrite(file.bytes, c.image.bytes, S.fromRadio ? S.model.base?.bytes : null, { forceKeys });
		}
		const kept = keepIdentity(file, c.image);
		const differs = IDENTITY.some(([a, b]) => kept.bytes.subarray(a, b).some((x, i) => x !== file.bytes[a + i]));
		const plans = { file: await c.transport.plan(file, c.image, { iddb }) };
		plans.kept = differs ? await c.transport.plan(kept, c.image, { iddb }) : plans.file;
		let keep = keepPref() && differs;
		const choice = () => (keep ? { want: kept, ...plans.kept } : { want: file, ...plans.file });
		diag.note("write plan", { bytes: choice().bytes, sectors: choice().plan.length, iddb, keep });
		const prepared = c.prepared ? `${t("editor.storage.done", { radio: c.radio.name })} ` : "";
		c.prepared = false;
		// by the plan, not its bytes: a block written blank counts no bytes
		if (!choice().plan.length) return say(prepared + t("editor.write_nothing", { radio: c.radio.name }), "ok");
		const summary = h("p", {});
		const summarize = () => {
			const { bytes } = choice();
			const text = [t("editor.write_summary", { radio: c.radio.name, bytes: fmtNum(bytes), seconds: estimate(bytes, c.cable, choice().blocks) })];
			if (iddb) text.push(t(c.transport.fast ? "editor.write_iddb_fast" : "editor.write_iddb", { n: dbHeader(file.bytes)?.count ?? 0 }));
			if (older) text.push(t("editor.write_iddb_older"));
			if (older?.dropped) text.push(t("editor.write_iddb_cut", { dropped: fmtNum(older.dropped) }));
			summary.textContent = text.join(" ");
		};
		summarize();
		const body = [summary];
		// offered only when the radio's identity differs from the file's: otherwise there's nothing to keep
		if (differs) {
			const g = decodeGeneral(c.image.bytes), none = t("editor.keep_identity_none");
			const box = h("input", { type: "checkbox", checked: keep, onchange: () => {
				keep = box.checked;
				keepPref(keep);
				summarize();
			} });
			body.push(h("label", {}, box, " ", t("editor.keep_identity")),
				h("p", { class: "small muted" }, t("editor.keep_identity_help", { name: g.radioName || none, id: g.dmrId || none })));
		}
		dialog(t("editor.write"), body, t("editor.write"), (close) => {
			close();
			writeChosen(c, choice(), iddb, prepared);
		});
	} catch (e) {
		await fail(stage, e);
	}
}

// The ID database rewritten in format C for a radio that reads it, as one undoable change; Write to Radio sends it
function upgradeIddb() {
	let r = null;
	change(t("editor.iddb.convert"), () => {
		r = convertIddb(S.model, "C", iddbEnd(S.conn?.radio));
		return r ? undefined : false;
	});
	if (!r) return;
	S.iddbChanged = true;
	say(t("editor.iddb.converted", { n: r.count }), "ok");
}

// Whether the last write kept the radio's own identity: remembered in this browser for the next radio
function keepPref(v) {
	const k = "rfoundry-editor-keep-identity";
	try {
		if (v === undefined) return localStorage.getItem(k) === "1";
		localStorage.setItem(k, v ? "1" : "0");
	} catch {
		// private mode: not remembered
	}
	return !!v;
}

function writeChosen(c, { want }, iddb, prepared) {
	return exclusive(async () => {
		let step = "write codeplug";
		const t0 = performance.now();
		try {
			const res = await withProgress(t("editor.writing", { radio: c.radio.name }), async (bar, signal) => {
				// the CPS rewrites the whole codeplug with a database; the fast protocol checks every block's CRC itself
				const r = await c.transport.write(want, iddb && !c.transport.fast ? null : c.image, { iddb, signal, progress: (n, total) => bar.set(n, total, t("editor.progress.write")) });
				step = "verify codeplug";
				await c.transport.verify(want, r.plan, { progress: (n, total) => bar.set(n, total, t("editor.progress.verify")) });
				step = "finish write";
				await c.transport.finish();
				return r;
			});
			diag.note("write done", { bytes: res.bytes, sectors: res.sectors });
			reportWrite({ sim: S.sim, conn: c, model: S.model, ok: true, bytes: res.bytes, ms: performance.now() - t0 });
			c.image = want.clone();
			if (iddb) c.dbKnown = true;
			S.iddbChanged = false;
			S.model.base = want;
			S.fromRadio = true;
			S.model.iddb = dbHeader(want.bytes);	// format N when it went to a radio that reads only that
			S.dirty = false;
			refresh();
			say(prepared + t("editor.write_done", { radio: c.radio.name, bytes: fmtNum(res.bytes) }), "ok", { offerSupport: true });
		} catch (e) {
			reportWrite({ sim: S.sim, conn: c, model: S.model, ok: false, reason: diag.scrub(`${step}: ${e?.name && e.name !== "Error" ? e.name + ": " : ""}${e?.message || e}`), ms: performance.now() - t0 });
			await fail(step, e);
		}
	});
}

// N2UGS: an APRS Map (aprsmappart.js) to the radio, on its own: only its 4 KB blocks that differ (transport.js
// writeMap). Refused before anything is written by firmware without the map, and by a radio whose ID database still
// reaches into the map's area (one written before the CPS kept it below)
async function writeMapToRadio(bytes) {
	let stage = "connect";
	try {
		const c = await connect();
		if (!c) return;
		await c.transport.identify(S.radios);
		if (c.transport.probe.version?.programming_locked === "1") throw new TransportError("programming_locked");
		if (!c.transport.aprsMap) return say(t("editor.amap.no_firmware", { radio: c.radio.name }), "warn");
		if (c.transport.mapBase == null) throw new TransportError("map_no_room");
		stage = "prepare radio";
		if (!await ensureStorage(c)) return;
		stage = "check radio";
		await onLine(c);
		stage = "check id database";
		if (await c.transport.mapOverlapsIddb()) return say(t("editor.amap.iddb_overlap"), "bad");
		stage = "write map";
		const res = await withProgress(t("editor.amap.writing", { radio: c.radio.name }), async (bar, signal) => {
			const r = await c.transport.writeMap(bytes, { signal, progress: (n, total) => bar.set(n, total, t("editor.progress.write")) });
			if (r.plan.length) {
				stage = "verify map";
				await c.transport.verify(null, r.plan, { progress: (n, total) => bar.set(n, total, t("editor.progress.verify")) });
			}
			stage = "finish write";
			await c.transport.finish();
			return r;
		});
		diag.note("map written", { bytes: res.bytes, sectors: res.sectors });
		say(res.sectors ? t("editor.amap.written", { radio: c.radio.name, n: res.sectors }) : t("editor.amap.same", { radio: c.radio.name }), "ok");
	} catch (e) {
		await fail(stage, e);
	}
}

async function dropConnection() {
	if (!S.conn) return;
	S.lastRadioImage = S.conn.image || S.lastRadioImage;	// a bug report can still offer it
	await S.conn.transport.close();
	S.conn = null;
	refresh();
}

// --- Undo ---

function undo() {
	if (S.history.undo(S.model) !== null) {
		S.dirty = true;
		refresh();
		draftSoon();
	}
}

function redo() {
	if (S.history.redo(S.model) !== null) {
		S.dirty = true;
		refresh();
		draftSoon();
	}
}

document.addEventListener("keydown", (e) => {
	if (!(e.ctrlKey || e.metaKey) || e.target.closest("input, select, textarea, dialog")) return;
	const k = e.key.toLowerCase();
	if (k === "z" && !e.shiftKey) {
		e.preventDefault();
		undo();
	} else if ((k === "z" && e.shiftKey) || k === "y") {
		e.preventDefault();
		redo();
	}
});

// --- Dialogs ---

function dialog(title, body, okLabel, onOk, onClose = () => {}, { cancel = t("editor.cancel"), primary = true } = {}) {
	const d = h("dialog", { class: "confirm editor-dialog" });
	const close = () => d.close();
	const acts = h("div", { class: "confirm-actions" }, button(cancel, close));
	if (okLabel) acts.append(button(okLabel, () => onOk(close), { primary }));
	d.append(h("h2", {}, title), ...body, acts);
	d.addEventListener("close", () => {
		d.remove();
		onClose();
	});
	document.body.append(d);
	d.showModal();
	return d;
}

function confirmDialog(text, okLabel, onOk, { onClose = () => {}, ...opts } = {}) {
	return dialog(okLabel, [h("p", {}, text)], okLabel, (close) => {
		close();
		onOk();
	}, onClose, opts);
}

// --- What other modules (CSV, YAML, contacts) get from the page ---

// RadioWorks (W2WFP): what its screens (kpg.js, scan.js, talkgroups.js) use
function kpgCtx() {
	return { model: S.model, t, h, button, change, refresh, openChannel: (r) => r && openRecord("channels", r), api: api() };
}

function api() {
	return {
		get model() { return S.model; },
		t, h, button, notice, say, change, load, refresh, download, dialog, confirmDialog,
		get fileName() { return S.fileName; },
		get tab() { return S.tab; },
		show,
		get radio() { return S.conn?.radio || null; },
		// whether the connected radio reads a format C ID database; null without a radio
		get compact() { return S.conn ? S.conn.transport.compact : null; },
		upgradeIddb,
		get radios() { return S.radios; },
		root: ROOT,
		markIddb() {
			S.iddbChanged = true;
			S.iddbSkipped = null;
		},
		// the radio's ID database when a read skipped it ({count, bytes, seconds}), and reading it now
		get iddbSkipped() { return S.iddbSkipped; },
		readSkippedIddb,
		writeMap: (bytes) => exclusive(() => writeMapToRadio(bytes)),	// N2UGS: the APRS Map tab
		encode: () => encode(S.model),
		decode, numberAll,
	};
}

// --- Start ---

// What a bug report says about the editor: no names, callsigns or IDs (automatic error reports carry it too)
function reportContext() {
	const c = S.conn, m = S.model;
	return {
		sim: S.sim,
		radio: c ? { id: c.radio?.id, board: c.probe?.board, git: c.probe?.git, features: c.probe?.features, codec: c.probe?.codec, cable: c.cable, storage: c.storage?.region } : null,
		codeplug: m ? { channels: m.channels.length, zones: m.zones.length, contacts: m.contacts.length, iddb: m.iddb?.count || 0,
			dirty: S.dirty, iddbChanged: S.iddbChanged, errors: problems().filter((p) => p.level === "error").length } : null,
		tab: S.tab,
	};
}

// What the user may add to a report: the codeplug being edited and the one last read from the radio
function reportFiles() {
	const out = [];
	if (S.model) out.push({ name: "codeplug-edited.bin", label: t("report.attach_codeplug"), data: () => secretFreeBytes(encode(S.model)) });
	const radio = S.conn?.image || S.lastRadioImage;
	if (radio) out.push({ name: "codeplug-radio.bin", label: t("report.attach_radio"), data: () => secretFreeBytes(radio) });
	return out;
}

async function start() {
	initReporting({ tool: "editor", context: reportContext, attachments: reportFiles });
	initUsage();
	root.replaceChildren(h("div", { class: "ed-head" }, h("div", { class: "ed-doc" }, docIcon(), status), toolbar), messages, h("aside", { class: "ed-rail" }, tabs), view);
	try {
		const r = await fetch(`${ROOT}data/radios.json`);
		S.radios = (await r.json()).radios || [];
	} catch {
		S.radios = [];
	}
	const draft = await loadDraft();
	if (draft?.bytes) {
		load(decode(imageFrom(draft.bytes)), draft.name || "codeplug");
		S.dirty = !!draft.dirty;
		refresh();
		say(t("editor.draft_restored", { time: fmtDate(new Date(draft.at), { dateStyle: "medium", timeStyle: "short" }) }), "info");
	} else load(empty(), "codeplug");
	if (!serialSupported() && !S.sim) say(t("editor.no_serial"), "info");
	if (S.sim) say(t("editor.sim"), "info");
}

start();

export { S, refLabel };
