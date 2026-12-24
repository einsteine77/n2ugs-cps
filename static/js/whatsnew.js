// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// What's new: once per release, a window with what changed in the firmware and the CPS (data/changes.json, newest
// first), and again from any [data-whatsnew] button. Remembers the release seen in this browser only.

const KEY = "n2ugs-whatsnew";
const body = document.body;
const root = body.dataset.root ?? "";
const home = body.dataset.home ?? "";
const lang = (document.documentElement.lang || "en").split("-")[0];
const UI = {
	en: { heading: "What's new", fw: "Firmware", cps: "CPS", radio: "On the radio", editor: "In the CPS",
		how: "How to update", flash: "Update the Radio", close: "Got It", dismiss: "Close" },
	es: { heading: "Novedades", fw: "Firmware", cps: "CPS", radio: "En la radio", editor: "En el CPS",
		how: "Cómo actualizar", flash: "Actualizar la radio", close: "Entendido", dismiss: "Cerrar" },
	pl: { heading: "Co nowego", fw: "Oprogramowanie", cps: "CPS", radio: "W radiu", editor: "W CPS",
		how: "Jak zaktualizować", flash: "Zaktualizuj radio", close: "Rozumiem", dismiss: "Zamknij" },
	fr: { heading: "Nouveautés", fw: "Firmware", cps: "CPS", radio: "Sur la radio", editor: "Dans le CPS",
		how: "Comment mettre à jour", flash: "Mettre à jour la radio", close: "Compris", dismiss: "Fermer" },
	ru: { heading: "Что нового", fw: "Прошивка", cps: "CPS", radio: "На рации", editor: "В CPS",
		how: "Как обновиться", flash: "Обновить рацию", close: "Понятно", dismiss: "Закрыть" },
	de: { heading: "Neuigkeiten", fw: "Firmware", cps: "CPS", radio: "Am Funkgerät", editor: "In der CPS",
		how: "So aktualisieren Sie", flash: "Funkgerät aktualisieren", close: "Verstanden", dismiss: "Schließen" },
	it: { heading: "Novità", fw: "Firmware", cps: "CPS", radio: "Sulla radio", editor: "Nel CPS",
		how: "Come aggiornare", flash: "Aggiorna la radio", close: "Ho capito", dismiss: "Chiudi" },
	pt: { heading: "Novidades", fw: "Firmware", cps: "CPS", radio: "No rádio", editor: "No CPS",
		how: "Como atualizar", flash: "Atualizar o rádio", close: "Entendi", dismiss: "Fechar" },
	sr: { heading: "Šta je novo", fw: "Firmver", cps: "CPS", radio: "Na radiju", editor: "U CPS-u",
		how: "Kako ažurirati", flash: "Ažuriraj radio", close: "Razumem", dismiss: "Zatvori" },
	el: { heading: "Τι νέο υπάρχει", fw: "Firmware", cps: "CPS", radio: "Στον ασύρματο", editor: "Στο CPS",
		how: "Πώς γίνεται η ενημέρωση", flash: "Ενημέρωση ασυρμάτου", close: "Εντάξει", dismiss: "Κλείσιμο" },
	fil: { heading: "Ano ang bago", fw: "Firmware", cps: "CPS", radio: "Sa radyo", editor: "Sa CPS",
		how: "Paano mag-update", flash: "I-update ang Radyo", close: "Sige", dismiss: "Isara" },
	ms: { heading: "Apa yang baharu", fw: "Firmware", cps: "CPS", radio: "Pada radio", editor: "Dalam CPS",
		how: "Cara mengemas kini", flash: "Kemas Kini Radio", close: "Faham", dismiss: "Tutup" },
	/* more languages: tools/langs.py */
};
const T = UI[lang] || UI.en;

let seen = null;
try {
	seen = localStorage.getItem(KEY);
} catch {
	// no storage: the window shows on each visit until closed, which is acceptable
}

function el(tag, attrs = {}, ...kids) {
	const n = document.createElement(tag);
	for (const [k, v] of Object.entries(attrs)) n.setAttribute(k, v);
	n.append(...kids.filter((k) => k != null));
	return n;
}
const list = (items) => el("ul", {}, ...items.map((t) => el("li", {}, t)));

function show(rel) {
	const txt = rel[lang] || rel.en;
	const dlg = el("dialog", { class: "whatsnew", "aria-labelledby": "wn-title" });
	const done = () => {
		try {
			localStorage.setItem(KEY, rel.id);
		} catch {
			// not kept
		}
		dlg.close();
	};
	const close = el("button", { type: "button", class: "btn btn-primary" }, T.close);
	close.addEventListener("click", done);
	const x = el("button", { type: "button", class: "wn-x", "aria-label": T.dismiss }, "×");
	x.addEventListener("click", done);
	dlg.append(
		el("header", { class: "wn-head" },
			el("span", { class: "wn-mark", "aria-hidden": "true" }),
			el("div", {},
				el("p", { class: "wn-kicker" }, T.heading),
				el("h2", { id: "wn-title" }, txt.title)),
			x),
		el("p", { class: "wn-chips" },
			el("span", { class: "wn-chip" }, `${T.fw} `, el("code", {}, rel.firmware)),
			el("span", { class: "wn-chip" }, `${T.cps} `, el("code", {}, rel.cps))),
		el("div", { class: "wn-cols" },
			el("section", {}, el("h3", {}, T.radio), list(txt.firmware)),
			txt.cps?.length ? el("section", {}, el("h3", {}, T.editor), list(txt.cps)) : null),	// a firmware-only release has none
		txt.note ? el("p", { class: "notice wn-note" }, txt.note) : null,
		el("footer", { class: "wn-foot" },
			el("a", { href: `${home}index.html#update-title` }, T.how),
			el("a", { class: "btn", href: `${home}flash/index.html` }, T.flash),
			close));
	dlg.addEventListener("cancel", done);
	dlg.addEventListener("close", () => dlg.remove());
	body.append(dlg);
	dlg.showModal();
	close.focus();
}

fetch(`${root}data/changes.json`, { cache: "no-cache" })
	.then((r) => (r.ok ? r.json() : null))
	.then((d) => {
		const rel = d?.releases?.[0];
		if (!rel) return;
		for (const b of document.querySelectorAll("[data-whatsnew]")) {
			b.hidden = false;
			b.addEventListener("click", () => show(rel));
		}
		if (seen !== rel.id) show(rel);
	})
	.catch(() => {});	// offline with no cached copy: nothing to show
