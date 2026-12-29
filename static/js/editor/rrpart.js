// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// W2WFP (docs/spec/w2wfp.md 17): the EZ Importer (Import from RadioReference) in the Codeplug Editor. The dialog takes a table pasted from
// a RadioReference page or a CSV file (RadioReference's download, or a spreadsheet), shows what it found, and adds it
// as one undoable change. Open File sends a CSV with RadioReference's columns here too. A whole P25 trunked system page
// pasted makes (or updates) that trunked system: its identity, sites, control channels and talkgroups.

import { register } from "./extensions.js?v=5b14859727";
import { parseRr, importRr, previewRr, parseRrSystem, previewRrSystem, importRrSystem, parseSheet, importSheet, RrError } from "../codeplug/rr.js?v=b606e005c6";
import { TRUNK } from "../codeplug/kpg.js?v=96deca56fa";

// A CSV that is a RadioReference table (and not one of the editor's own tables or a CHIRP file): RadioReference's
// "Alpha Tag" column, and a table parseRr reads
function looksRr(text) {
	if (!/alpha\s*tag/i.test(String(text).slice(0, 2000))) return false;
	try {
		parseRr(text);
		return true;
	} catch {
		return false;
	}
}

register({
	async openText(f, name, api) {
		if (f.kind !== "csv" || !looksRr(f.text)) return false;
		openRrImport(api, f.text, name.replace(/\.[^.]*$/, ""));
		return true;
	},
});

export function openRrImport(api, text = "", zoneName = "RadioReference") {
	const { t, h, model: m } = api;
	const area = h("textarea", { rows: 10, class: "w2-rr-paste", spellcheck: "false", placeholder: t("editor.rr.paste_ph") });
	area.value = text;
	const file = h("input", { type: "file", accept: ".csv,.txt,.tsv,text/csv" });
	const zoneIn = h("input", { type: "text", value: zoneName.slice(0, 16), maxlength: 16 });
	const perSection = h("input", { type: "checkbox", id: "rr-zones", checked: true });
	const skipDep = h("input", { type: "checkbox", id: "rr-dep", checked: true });
	const hamTx = h("input", { type: "checkbox", id: "rr-ham", checked: true });
	const trunks = (m.w2systems ?? []).map((s, i) => [s, i]).filter(([s]) => TRUNK[s.proto] && s.trunk);
	const trunkSel = h("select", {}, h("option", { value: "-1" }, t("editor.rr.tg_contacts_only")),
		...trunks.map(([s, i]) => h("option", { value: String(i) }, s.name)));
	const tgRow = h("div", { class: "form-row", hidden: true }, h("label", {}, t("editor.rr.tg_system")), trunkSel);
	// W2WFP (w2wfp.md 28): a system's talkgroups as its own contacts only, no channels
	const tgCh = h("input", { type: "checkbox", id: "rr-tgch", checked: true });
	const tgChRow = h("div", { class: "form-row", hidden: true }, h("label", { for: tgCh.id }, tgCh, " ", t("editor.rr.tg_channels")));
	const showTgCh = () => (tgChRow.hidden = tgRow.hidden || trunkSel.value === "-1");
	trunkSel.addEventListener("change", showTgCh);
	const skipEnc = h("input", { type: "checkbox", id: "rr-enc", checked: true });
	const encRow = h("div", { class: "form-row", hidden: true }, h("label", { for: skipEnc.id }, skipEnc, " ", t("editor.rr.skip_encrypted")));
	const zoneRow = h("div", { class: "form-row" }, h("label", {}, t("editor.rr.zone")), zoneIn);
	const hamRow = h("div", { class: "form-row" }, h("label", { for: hamTx.id }, hamTx, " ", t("editor.rr.ham_tx")));
	const preview = h("p", { class: "small" });
	const sysBox = h("div", { class: "w2-rr-sys", hidden: true });
	let parsed = null, system = null, sheet = null;
	const hex = (v, n) => (v == null ? t("editor.rr.sys.any") : v.toString(16).toUpperCase().padStart(n, "0"));
	// A system page: what it found, and what the radio can't do with it
	const showSystem = (sp) => {
		const p = previewRrSystem(sp, { skipDeprecated: skipDep.checked, skipEncrypted: skipEnc.checked });
		const line = (key, params, cls = "small") => h("p", { class: cls }, t(key, params));
		const warn = (key, params) => line(key, params, "small notice");
		const nac = sp.nacs > 1 ? t("editor.rr.sys.nac_sites", { n: sp.nacs }) : hex(sp.ccNac, 3);
		sysBox.replaceChildren(
			h("p", { class: "small" }, h("strong", {}, sp.name || "—"), sp.type ? ` · ${sp.type}` : ""),
			line("editor.rr.sys.identity", { wacn: hex(sp.wacn, 5), sysid: hex(sp.sysid, 3), nac }),
			line("editor.rr.sys.sites", p),
			line("editor.rr.sys.talkgroups", p),
			...(p.unmarked ? [warn("editor.rr.sys.unmarked", { n: p.unmarked })] : []),
			...(!p.sites ? [warn("editor.rr.sys.no_sites")] : []),
			...(!p.fits ? [warn("editor.rr.sys.too_big")] : []),
			...(sp.phase2 || p.phase2 ? [warn("editor.rr.sys.phase2", { n: p.phase2 })] : []),
			...(p.encrypted ? [line(skipEnc.checked ? "editor.rr.sys.encrypted_skip" : "editor.rr.sys.encrypted", { n: p.encrypted })] : []),
			...(p.partial ? [line("editor.rr.sys.partial", { n: p.partial })] : []),
			line("editor.rr.sys.listen", {}, "small muted"),
		);
	};
	const update = () => {
		parsed = system = sheet = null;
		tgRow.hidden = encRow.hidden = sysBox.hidden = true;
		zoneRow.hidden = hamRow.hidden = false;
		if (!area.value.trim()) {
			preview.textContent = t("editor.rr.nothing");
			preview.className = "small muted";
			return;
		}
		// A spreadsheet with the editor's own channel or contact columns (w2wfp.md 17.2): first, since its Name and
		// Talkgroup columns would read as a RadioReference talkgroup table
		sheet = parseSheet(area.value);
		if (sheet) {
			hamRow.hidden = true;
			preview.textContent = t(`editor.rr.found_sheet_${sheet.table}`, { n: sheet.rows });
			preview.className = "small";
			return;
		}
		const sp = parseRrSystem(area.value);
		if (sp) {
			zoneRow.hidden = !sp.partial;	// the sites alone don't name the system
			hamRow.hidden = true;
			if (sp.proto !== "p25") {
				preview.textContent = t(`editor.rr.err.trunk_${sp.proto}`, { type: sp.type });
				preview.className = "small ed-err";
				return;
			}
			system = sp;
			preview.textContent = t("editor.rr.sys.found");
			preview.className = "small";
			encRow.hidden = sysBox.hidden = false;
			showSystem(sp);
			return;
		}
		try {
			parsed = parseRr(area.value);
			const p = previewRr(parsed, { skipDeprecated: skipDep.checked, skipEncrypted: skipEnc.checked });
			tgRow.hidden = encRow.hidden = parsed.kind !== "tg";
			showTgCh();
			preview.textContent = t(parsed.kind === "tg" ? "editor.rr.found_tg" : "editor.rr.found", p) +
				(parsed.kind === "conv" ? " " + parsed.sections.map((s) => s.name || zoneIn.value).filter((x, i, a) => a.indexOf(x) === i).join(", ") : "");
			preview.className = "small";
		} catch (e) {
			if (!(e instanceof RrError)) throw e;
			preview.textContent = t("editor.rr.err.not_rr");
			preview.className = "small ed-err";
		}
	};
	area.addEventListener("input", update);
	skipDep.addEventListener("change", update);
	skipEnc.addEventListener("change", update);
	zoneIn.addEventListener("input", update);
	file.addEventListener("change", async () => {
		const f = file.files?.[0];
		if (!f) return;
		area.value = await f.text();
		if (zoneIn.value === "RadioReference") zoneIn.value = f.name.replace(/\.[^.]*$/, "").slice(0, 16);
		update();
	});
	update();
	const check = (el, key) => h("div", { class: "form-row" }, h("label", { for: el.id }, el, " ", t(key)));
	const body = [
		h("p", { class: "small muted" }, t("editor.rr.help")),
		area,
		h("div", { class: "form-row" }, h("label", {}, t("editor.rr.or_file")), file),
		preview,
		sysBox,
		h("div", { class: "form-grid" },
			zoneRow,
			check(perSection, "editor.rr.per_section"), check(skipDep, "editor.rr.skip_deprecated"), hamRow, encRow,
			tgRow, tgChRow),
		h("p", { class: "small muted" }, t("editor.rr.tx_note")),
	];
	api.dialog(t("editor.rr.title"), body, t("editor.rr.import"), (close) => {
		update();
		if (!parsed && !system && !sheet) return;
		let result = null, error = null;
		api.change(t("editor.rr.undo"), () => {
			try {
				result = sheet
					? importSheet(api.model, sheet, { zones: perSection.checked, zoneName: zoneIn.value.trim() || "Spreadsheet" })
					: system
					? importRrSystem(api.model, system, { skipDeprecated: skipDep.checked, skipEncrypted: skipEnc.checked, zones: perSection.checked, name: zoneIn.value.trim() })
					: importRr(api.model, parsed, {
						skipDeprecated: skipDep.checked, hamTx: hamTx.checked, zones: perSection.checked, skipEncrypted: skipEnc.checked,
						zoneName: zoneIn.value.trim() || "RadioReference", trunk: Number(trunkSel.value), tgChannels: tgCh.checked,
					});
			} catch (e) {
				if (!(e instanceof RrError)) throw e;
				error = e;
				return false;
			}
		});
		if (error) {
			preview.textContent = t(`editor.rr.err.${error.code}`, { type: system?.type ?? "" });
			preview.className = "small ed-err";
			return;
		}
		close();
		const notes = result.notes.map((x) => t(`editor.rr.note.${x.code}`, { n: x.n })).join(" ");
		const warn = result.notes.some((x) => x.code !== "updated");
		api.say(t(system ? "editor.rr.imported_sys" : "editor.rr.imported", result.counts) + (notes ? " " + notes : ""), warn ? "warn" : "ok");
	});
}
