// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Import from RepeaterBook, on the Channels and Zones tabs. The desktop app (electron/preload.js) searches a county with
// the user's token; the web editor (rbweb.js) looks up one callsign in one state after
// Authorize with RepeaterBook. With neither there is no button. Each search is started by hand;
// repeaters are ticked one by one (there is no "all"), and what was found is forgotten when the window closes.

import { register } from "./extensions.js?v=f1b127df20";
import { existing, importRepeaters, listingUrl, modesOf, onAir, rxOf, SITE, TOKENS, toneOf, txOf, webRow } from "../codeplug/repeaterbook.js";
import { overLimits } from "../codeplug/rrsystem.js";
import { LIMITS } from "../codeplug/records.js?v=35cfc1ecc9";
import { countiesOf } from "../codeplug/uscounties.js";
import { snapshot, restore } from "./undo.js";
import { webBridge } from "./rbweb.js";

const bridge = () => globalThis.n2ugsRepeaterBook ?? webBridge();
const AUTHORIZE = "Authorize with RepeaterBook";	// RepeaterBook's own name for it, in every language
const APPROVALS = `${SITE}user/oauth/authorizations.php`;

register({
	tableActions: (tab, api) => (bridge() && (tab === "channels" || tab === "zones")
		? [api.button(api.t("editor.rb.button"), () => openRbImport(api, tab), { quiet: true })] : []),
});

// The credits, at the foot of the page
if (bridge()) {
	const a = Object.assign(document.createElement("a"), { href: SITE, target: "_blank", rel: "noopener noreferrer", textContent: "Data courtesy of RepeaterBook.com" });
	const p = document.createElement("p");
	p.append(a);
	document.querySelector(".site-footer .wrap")?.append(p);
}

export const STATES = [["01", "Alabama"], ["02", "Alaska"], ["04", "Arizona"], ["05", "Arkansas"], ["06", "California"], ["08", "Colorado"], ["09", "Connecticut"],
	["10", "Delaware"], ["11", "District of Columbia"], ["12", "Florida"], ["13", "Georgia"], ["15", "Hawaii"], ["16", "Idaho"], ["17", "Illinois"], ["18", "Indiana"],
	["19", "Iowa"], ["20", "Kansas"], ["21", "Kentucky"], ["22", "Louisiana"], ["23", "Maine"], ["24", "Maryland"], ["25", "Massachusetts"], ["26", "Michigan"],
	["27", "Minnesota"], ["28", "Mississippi"], ["29", "Missouri"], ["30", "Montana"], ["31", "Nebraska"], ["32", "Nevada"], ["33", "New Hampshire"],
	["34", "New Jersey"], ["35", "New Mexico"], ["36", "New York"], ["37", "North Carolina"], ["38", "North Dakota"], ["39", "Ohio"], ["40", "Oklahoma"],
	["41", "Oregon"], ["42", "Pennsylvania"], ["44", "Rhode Island"], ["45", "South Carolina"], ["46", "South Dakota"], ["47", "Tennessee"], ["48", "Texas"],
	["49", "Utah"], ["50", "Vermont"], ["51", "Virginia"], ["53", "Washington"], ["54", "West Virginia"], ["55", "Wisconsin"], ["56", "Wyoming"]];
// The web lookup's Canadian provinces and territories, by RepeaterBook's numbers
export const PROVINCES = [["CA01", "Alberta"], ["CA02", "British Columbia"], ["CA03", "Manitoba"], ["CA04", "New Brunswick"], ["CA05", "Newfoundland and Labrador"],
	["CA13", "Northwest Territories"], ["CA07", "Nova Scotia"], ["CA14", "Nunavut"], ["CA08", "Ontario"], ["CA09", "Prince Edward Island"], ["CA10", "Quebec"],
	["CA11", "Saskatchewan"], ["CA12", "Yukon"]];

export function openRbImport(api, tab) {
	const { t, h, button } = api, rb = bridge();
	const K = (k, p) => t(`editor.rb.${k}`, p);
	const link = (href, text) => h("a", { href, target: "_blank", rel: "noopener noreferrer" }, text);
	const field = (label, el) => h("label", { class: "rr-field" }, h("span", {}, label), el);
	const credit = (text) => h("p", { class: "rb-credit" }, link(SITE, text || "Data courtesy of RepeaterBook.com"));

	let open = true, timer = 0;
	const found = new Map();	// this window's searches: state and county to {rows, more}
	const picked = new Map();	// "listing mode" to {row, mode}
	const main = h("div", { class: "rr-main" }), status = h("p", { class: "small rr-status", role: "status" });
	let next = () => {};
	const d = api.dialog(K("title"), [main, status], K("import"), () => next(), () => {
		open = false;
		clearInterval(timer);
		rb.onAuth?.(() => {});
		found.clear();
		picked.clear();
	}, { cancel: t("editor.rr.done") });
	d.classList.add("rr-dialog");
	const ok = d.querySelector(".confirm-actions button:last-child");
	const say = (text = "", bad = false) => {
		status.textContent = text;
		status.classList.toggle("ed-err", bad);
	};
	const clock = (at) => new Date(at).toLocaleTimeString([], { hour: "numeric", minute: "2-digit" });
	const refused = (r) => K(`${rb.web && ["token", "denied", "call", "state"].includes(r.error) ? "web" : "err"}.${r.error}`, { time: r.until ? clock(r.until) : "", n: r.until ? Math.max(1, Math.ceil((r.until - Date.now()) / 1000)) : 0 }) +
		(r.answer ? ` ${K("answer", { text: r.answer })}` : "");

	// --- The token ---

	function askToken(st, message = "") {
		const input = h("input", { type: "password", autocomplete: "off", spellcheck: "false", maxlength: 260, required: true });
		const go = async () => {
			if (!input.reportValidity()) return;
			const r = await rb.setToken(input.value);
			input.value = "";
			if (!open) return;
			if (r.error) say(K(`err.${r.error}`), true);
			else findScreen(r);
		};
		main.replaceChildren(h("p", {}, K("token_help"), " ", link(TOKENS, K("token_link"))),
			h("form", { class: "rr-signin", onsubmit: (e) => {
				e.preventDefault();
				go();
			} }, field(K("token"), input), h("button", { type: "submit", hidden: true })),
			h("p", { class: "small muted" }, K("token_where")), credit());
		ok.hidden = false;
		ok.disabled = false;
		ok.textContent = K("token_save");
		next = go;
		say(message, !!message);
		input.focus();
	}

	// --- Search, tick, import ---

	function findScreen(st) {
		let left = st.left, until = st.until, busy = false, ends = st.ends ?? 0, blocked = st.blocked ?? 0;
		const state = h("select", { required: true }, h("option", { value: "" }, t("editor.rr.choose")), ...[...STATES, ...(rb.web ? PROVINCES : [])].map(([id, name]) => h("option", { value: id }, name)));
		// The state's counties, and a name typed in for one RepeaterBook spells another way
		const county = h("select", { required: true, disabled: true });
		const other = h("input", { type: "text", maxlength: 60, autocomplete: "off" }), otherField = field(K("county_name"), other);
		otherField.hidden = true;
		state.addEventListener("change", () => {
			county.replaceChildren(h("option", { value: "" }, t("editor.rr.choose")), ...countiesOf(state.value).map((n) => h("option", { value: n }, n)), h("option", { value: "?" }, K("county_other")));
			county.disabled = !state.value;
			county.dispatchEvent(new Event("change"));
		});
		// The web lookup's one exact callsign, in the county's place
		const call = h("input", { type: "text", minlength: 3, maxlength: 10, pattern: "[A-Za-z0-9]{3,10}", autocomplete: "off", spellcheck: "false", autocapitalize: "characters", required: true });
		county.addEventListener("change", () => {
			otherField.hidden = county.value !== "?";
			other.required = !otherField.hidden;
			if (other.required) other.focus();
		});
		const go = h("button", { type: "submit", class: "btn" }, K("search")), use = h("p", { class: "small muted" });
		const results = h("div", { class: "rr-results" });
		const forget = button(K(rb.web ? "web.disconnect" : "token_forget"), async () => {
			const r = await rb.forget();
			if (!open) return;
			if (!rb.web) {
				askToken(r);
				return;
			}
			ends = 0;
			drawUse();
			say(K("web.disconnected"));
		}, { quiet: true });
		const signedIn = () => !rb.web || ends > Date.now();
		const drawUse = () => {
			const s = Math.ceil((until - Date.now()) / 1000);
			forget.hidden = !signedIn();
			if (!signedIn()) {
				go.disabled = blocked > Date.now();
				go.textContent = AUTHORIZE;
				use.textContent = go.disabled ? K("web.again", { time: clock(blocked) }) : "";
				return;
			}
			go.textContent = K("search");
			go.disabled = busy || s > 0;
			use.textContent = `${K("left", { n: left })}${s > 0 ? ` ${s <= 60 ? K("again_s", { n: s }) : K("again_at", { time: clock(until) })}` : ""}`;
		};
		clearInterval(timer);
		timer = setInterval(drawUse, 500);

		const search = async () => {
			if (busy) return;
			const name = rb.web ? call.value.trim().toUpperCase() : (county.value === "?" ? other : county).value.trim().replace(/\s+/g, " "), key = `${state.value} ${name.toLowerCase().replace(/ (county|parish|borough)$/, "")}`;
			const place = `${name}, ${state.selectedOptions[0].textContent}`;
			if (found.has(key)) {	// the same search again: what this window has
				say();
				list(found.get(key), place, name);
				return;
			}
			busy = true;
			drawUse();
			say(K("searching"));
			let r;
			try {
				r = await rb.search(state.value, name);
			} finally {
				busy = false;
			}
			if (!open) return;
			({ left, until } = r);
			ends = r.ends ?? 0;
			blocked = r.blocked ?? 0;
			drawUse();
			if (r.error === "token" && !rb.web) {
				askToken(r, refused(r));
				return;
			}
			if (r.error) {
				say(refused(r), true);
				return;
			}
			say();
			const x = { rows: rb.web ? r.rows.map((y) => webRow(y, state.value)).filter(Boolean) : r.rows, more: r.more, credit: r.credit };
			found.set(key, x);
			list(x, place, name);
		};
		// The window opens straight from the click; its answer comes to onAuth
		const authorize = () => (rb.authorize() ? say(K("web.waiting")) : say(K("web.blocked"), true));
		rb.onAuth?.((r) => {
			if (!open) return;
			({ left, until } = r);
			ends = r.ends ?? 0;
			blocked = r.blocked ?? 0;
			drawUse();
			if (r.error) say(refused(r), true);
			else say(K("web.connected"));
		});
		const form = h("form", { class: "rr-row", novalidate: rb.web, onsubmit: (e) => {
			e.preventDefault();
			if (!signedIn()) go.disabled || authorize();
			else if ((!rb.web || form.reportValidity()) && (!go.disabled || found.size)) search();
		} }, field(K(rb.web ? "web.state_province" : "state"), state), ...(rb.web ? [field(K("web.callsign"), call)] : [field(K("county"), county), otherField]), go);

		// Where they go. Zones: a new one to begin with; Channels: none
		const where = h("select", {}, h("option", { value: "none" }, K("zone_none")), h("option", { value: "new" }, K("zone_new")));
		const zoneName = h("input", { type: "text", maxlength: LIMITS.name });
		const nameField = field(K("zone_name"), zoneName);
		const tx = h("input", { type: "checkbox" });
		tx.checked = true;
		const sum = h("div", { class: "small" });
		const drawZones = (value) => {
			[...where.options].slice(2).forEach((o) => o.remove());
			api.model.zones.forEach((z, i) => where.append(h("option", { value: String(i) }, z.name)));
			where.value = value;
			nameField.hidden = where.value !== "new";
		};
		const zone = () => (where.value === "none" ? "" : where.value === "new" ? zoneName.value.trim() || K("zone_default") : api.model.zones[Number(where.value)]?.name ?? "");
		const run = (m) => importRepeaters(m, [...picked.values()], { zone: zone(), tx: tx.checked });
		// The import tried and taken back: what it would do, and whether it fits
		const drawSum = () => {
			nameField.hidden = where.value !== "new";
			ok.disabled = !picked.size;
			if (!picked.size) {
				sum.replaceChildren(h("p", { class: "muted" }, K("none_ticked")));
				return;
			}
			const m = api.model, s = snapshot(m);
			let r, over;
			try {
				r = run(m);
				({ over } = overLimits(m, { as: "conv" }, r));
			} finally {
				restore(m, s);
			}
			ok.disabled = over.length > 0;
			sum.replaceChildren(h("p", {}, K("adds", { n: r.counts.channels }), r.have ? ` ${K("have_n", { n: r.have })}` : ""),
				...(r.notes.length ? [h("ul", {}, ...r.notes.map((x) => h("li", {}, K(`note.${x.code}`, { n: x.n }))))] : []),
				...(over.length ? [h("p", { class: "ed-err" }, t("editor.rr.too_much", { what: over.map((k) => t(`editor.rr.room.${k}`)).join(", ") }))] : []));
		};
		for (const el of [where, zoneName, tx]) el.addEventListener("change", drawSum);

		let redraw = () => {};
		function list(x, place, name) {
			if (!zoneName.value || zoneName.dataset.auto === zoneName.value) zoneName.value = zoneName.dataset.auto = name.slice(0, LIMITS.name).trim();
			const mhz = (f) => (f / 1e6).toFixed(4).replace(/0$/, "");
			const tone = (s) => (toneOf(s).bad ? `${s}?` : toneOf(s).tone || K(rb.web && !String(s ?? "").trim() ? "web.not_listed" : "no_tone"));
			const draw = () => {
				const rows = x.rows.map((r, i) => {
					const modes = modesOf(r), rx = rxOf(r), up = txOf(r), id = `${r["State ID"]}-${r["Rptr ID"] ?? `${name}-${i}`}-${r.Frequency}`;
					const about = [mhz(rx), up ? K("input", { f: mhz(up) }) : K("no_input"), modes.includes("FM") ? K("tone", { up: tone(r.PL), down: tone(r.TSQ) }) : "",
						r["Nearest City"], r.Landmark, r.Use, onAir(r) ? "" : r["Operational Status"]].filter(Boolean).join(" · ");
					const boxes = modes.map((mode) => {
						const key = `${id} ${mode}`, had = existing(api.model, r, mode), b = h("input", { type: "checkbox" });
						b.checked = picked.has(key);
						b.setAttribute("aria-label", `${r.Callsign ?? ""} ${mhz(rx)} ${mode}`);
						b.addEventListener("change", () => {
							if (b.checked) picked.set(key, { row: r, mode });
							else picked.delete(key);
							drawSum();
						});
						return h("label", { class: "rb-mode" }, b, h("span", {}, mode), had ? h("span", { class: "small muted" }, K("have")) : null);
					});
					return h("div", { class: "rb-row", "data-text": `${r.Callsign ?? ""} ${about} ${modes.join(" ")}`.toLowerCase() },
						h("span", { class: "rr-name" }, r.Callsign || K("no_call")), link(listingUrl(r), K("listing")), h("span", { class: "small muted rb-about" }, about),
						h("span", { class: "rb-modes" }, ...(boxes.length ? boxes : [h("span", { class: "small muted" }, K("no_mode"))])));
				});
				const filter = h("input", { type: "search", oninput: () => {
					const q = filter.value.trim().toLowerCase();
					for (const r of rows) r.hidden = !r.dataset.text.includes(q);
				} });
				results.replaceChildren(...[credit(x.credit), h("h3", {}, K("found", { n: x.rows.length, place })), x.more ? h("p", { class: "small notice" }, K("more")) : null,
					x.rows.length ? null : h("p", { class: "small" }, K(rb.web ? "web.nothing" : "nothing")),
					rows.length > 12 ? field(t("editor.rr.filter"), filter) : null, h("div", { class: "rr-list rb-list" }, ...rows)].filter(Boolean));
			};
			redraw = draw;
			draw();
			drawSum();
			after.hidden = false;
			ok.hidden = false;
		}

		const after = h("div", { class: "rr-meter", hidden: true }, h("div", { class: "rr-row" }, field(K("zone"), where), nameField),
			h("label", { class: "rr-check" }, tx, h("span", {}, K("tx"))), sum);
		main.replaceChildren(...(rb.web ? [h("p", {}, K("web.help"))] : []), form, use, results, after, h("p", { class: "small muted" },
			...(rb.web ? [K("web.where"), " ", link(APPROVALS, K("web.manage"))] : [st.kept ? K("token_kept") : K("token_session")]), " ", forget));
		if (!results.childNodes.length) results.append(credit());
		ok.textContent = K("import");
		ok.hidden = true;
		next = () => {
			let r = null;
			const into = zone();
			api.change(K("title"), () => {
				r = run(api.model);
			});
			picked.clear();
			const done = `${K("imported", { n: r.counts.channels })}${into ? ` ${K("in_zone", { zone: into })}` : ""}`;
			api.say(done, "ok");
			const at = into ? api.model.zones.findIndex((z) => z.name === into) : -1;
			drawZones(at >= 0 ? String(at) : "none");
			redraw();
			drawSum();
			say(done);
		};
		drawZones(tab === "zones" ? "new" : "none");
		drawUse();
		drawSum();
		say();
		state.focus();
	}

	ok.hidden = true;
	rb.status().then((st) => {
		if (!open) return;
		if (rb.web && (st.error || !st.ready)) say(K("err.offline"), true);
		else if (st.token || rb.web) findScreen(st);
		else askToken(st);
	});
}
