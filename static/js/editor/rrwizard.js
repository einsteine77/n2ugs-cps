// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Import from RadioReference: sign in, find a place, choose a trunked system or its ordinary frequencies, review, import.
// Nothing is typed in or pasted but the sign-in and the place; what suits the radio is ticked to begin with. Each import
// is one undoable change. The sign-in lives until the window closes (codeplug/sources/radioreference.js).

import { RadioReference, SourceError, PREMIUM, US, distanceKm } from "../codeplug/sources/radioreference.js";
import { already, controls, groupUsable, importSystem, overLimits, profile, room, siteUsable, sortSites, startGroups, startSites, usableProfile } from "../codeplug/rrsystem.js";
import { importChannels, mayTransmit, rowUsable, systemName } from "../codeplug/rr.js?v=e6d0d58736";
import { snapshot, restore } from "./undo.js";

const STEPS = ["signin", "find", "pick", "review"];

export function openRrImport(api) {
	const { t, h, button } = api;
	const rr = new RadioReference();
	let open = true;
	const K = (k, p) => t(`editor.rr.${k}`, p);

	const steps = h("ol", { class: "rr-steps" }, ...STEPS.map((s) => h("li", {}, K(`step.${s}`))));
	const main = h("div", { class: "rr-main" });
	const status = h("p", { class: "small rr-status", role: "status" });
	let next = () => {};
	const d = api.dialog(K("title"), [steps, main, status], K("next"), () => next(), () => {
		open = false;
		rr.forget();
	});
	d.classList.add("rr-dialog");
	const ok = d.querySelector(".confirm-actions button:last-child");
	const back = button(K("back"), () => goBack());
	const cancel = d.querySelector(".confirm-actions button");
	ok.before(back);
	let goBack = () => {};

	const say = (text = "", bad = false) => {
		status.textContent = text;
		status.classList.toggle("ed-err", bad);
	};
	// A step's screen: el, the main button's words (null: none) and what it does, and the way back
	const show = (step, el, { label = null, onNext = () => {}, onBack = null } = {}) => {
		[...steps.children].forEach((li, i) => {
			if (STEPS[i] === step) li.setAttribute("aria-current", "step");
			else li.removeAttribute("aria-current");
		});
		main.replaceChildren(...[el].flat().filter(Boolean));
		main.scrollTop = 0;
		ok.hidden = !label;
		ok.textContent = label ?? "";
		ok.disabled = false;
		next = onNext;
		back.hidden = !onBack;
		goBack = onBack ?? (() => {});
		cancel.textContent = step === "find" ? K("done") : t("editor.cancel");
		say();
	};
	// Something from RadioReference: one at a time, an error in words
	let busy = false;
	const loading = async (fn) => {
		if (busy) return undefined;
		busy = true;
		main.inert = back.disabled = true;
		const was = ok.disabled;
		ok.disabled = true;
		say(K("loading"));
		try {
			const r = await fn();
			say();
			return open ? r : undefined;
		} catch (e) {
			if (!(e instanceof SourceError)) throw e;
			if (!open) return undefined;
			if (e.code === "expired") signIn();
			const known = ["sign_in", "premium", "too_many", "expired", "offline", "no_zip", "no_system", "not_ready"];
			say(K(`err.${known.includes(e.code) ? e.code : "other"}`), true);
			return undefined;
		} finally {
			busy = false;
			main.inert = back.disabled = false;
			ok.disabled = was;
		}
	};
	const field = (label, el) => h("label", { class: "rr-field" }, h("span", {}, label), el);

	// --- 1. Sign in ---

	function signIn() {
		const user = h("input", { type: "text", autocomplete: "username", autocapitalize: "none", spellcheck: "false", maxlength: 100, required: true });
		const pass = h("input", { type: "password", autocomplete: "current-password", maxlength: 200, required: true });
		const go = async () => {
			if (!user.reportValidity() || !pass.reportValidity()) return;
			const r = await loading(() => rr.signIn(user.value, pass.value));
			pass.value = "";
			if (r) find();
			else if (open) pass.focus();
		};
		const form = h("form", { class: "rr-signin", onsubmit: (e) => { e.preventDefault(); go(); } }, field(K("user"), user), field(K("pass"), pass),
			h("button", { type: "submit", hidden: true }));
		show("signin", [h("p", {}, K("signin_help"), " ", h("a", { href: PREMIUM, target: "_blank", rel: "noopener noreferrer" }, K("premium_link"))),
			form, h("p", { class: "small muted" }, K("where"))], { label: K("signin"), onNext: go });
		user.focus();
	}

	// --- 2. Find ---

	const place = { at: null, county: "", el: null };
	function find(message = "") {
		if (!place.el) place.el = findScreen();
		show("find", place.el);
		if (message) say(message);
	}

	function findScreen() {
		const results = h("div", { class: "rr-results" });
		const zip = h("input", { type: "text", inputmode: "numeric", pattern: "[0-9]{5}", maxlength: 5, required: true, autocomplete: "postal-code" });
		const zipForm = h("form", { class: "rr-row", onsubmit: async (e) => {
			e.preventDefault();
			const z = await loading(() => rr.zip(zip.value));
			if (!z) return;
			Object.assign(place, { at: z.at, county: z.name });
			await listAll(z, z.stid);
		} }, field(K("zip"), zip), h("button", { type: "submit", class: "btn" }, K("search")));
		const select = (onPick) => h("select", { disabled: true, onchange: (e) => onPick(Number(e.target.value)) });
		const fill = (el, rows, first = K("choose")) => {
			el.replaceChildren(h("option", { value: "" }, first), ...rows.map((r) => h("option", { value: String(r.id) }, r.name)));
			el.disabled = !rows.length;
		};
		const country = select(async (id) => {
			fill(county, []);
			fill(state, id ? await loading(() => rr.states(id)) ?? [] : []);
		});
		let whole = null;	// the state as it was read
		const state = select(async (id) => {
			fill(county, []);
			const s = id ? await loading(() => rr.state(id)) : null;
			if (!s) return;
			whole = s;
			fill(county, s.counties, K("whole_state"));
			Object.assign(place, { at: null, county: "" });
			list(s);
		});
		const county = select(async (id) => {
			if (!id) {
				Object.assign(place, { at: null, county: "" });
				list(whole);
				return;
			}
			const c = await loading(() => rr.county(id));
			if (!c) return;
			Object.assign(place, { at: null, county: c.name });
			await listAll(c, c.stid);
		});
		fill(country, []);
		fill(state, []);
		fill(county, []);
		// The countries, with the United States' states ready
		loading(async () => {
			const all = await rr.countries();
			fill(country, all);
			if (all.some((c) => c.id === US)) {
				country.value = String(US);
				fill(state, await rr.states(US));
			}
			return true;
		}).then((done) => done && zip.isConnected && zip.focus());

		// A county's systems, and its state's: a statewide system is listed there alone
		async function listAll(c, stid) {
			const s = stid ? await loading(() => rr.state(stid)) : null;
			const here = new Set(c.systems.map((x) => x.sid));
			list({ ...c, systems: [...c.systems, ...(s?.systems ?? []).filter((x) => !here.has(x.sid))] });
		}
		function list(x) {
			const row = (name, more, badge, cls, onclick) => h("button", { type: "button", class: "rr-hit", onclick, disabled: !onclick, "data-name": name.toLowerCase() },
				h("span", { class: "rr-name" }, name), more ? h("span", { class: "small muted" }, more) : null, badge ? h("span", { class: `rr-badge ${cls}` }, badge) : null);
			const sys = x.systems.map((s) => {
				const p = profile(s);
				const [k, cls] = p.as === "none" ? ["none", "off"] : p.may ? ["may", "on"] : p.follow ? ["follows", "on"] : ["cant", ""];
				return row(s.name, [s.city, s.type, s.flavor].filter(Boolean).join(" · "), K(`type.${k}`), cls, p.as === "none" ? null : () => chooseSystem(s.sid));
			});
			const fr = [...(x.groups.length ? [row(x.name, K("groups_n", { n: x.groups.length }), "", "", () => chooseFrequencies(x))] : []),
				...x.agencies.map((a) => row(a.name, "", "", "", async () => {
					const g = await loading(() => rr.agency(a.id));
					if (g) chooseFrequencies({ ...g, name: g.name || a.name });
				}))];
			const rows = [...sys, ...fr];
			const filter = h("input", { type: "search", oninput: () => {
				const q = filter.value.trim().toLowerCase();
				for (const r of rows) r.hidden = !r.dataset.name.includes(q);
			} });
			results.replaceChildren(...(rows.length > 12 ? [field(K("filter"), filter)] : []),
				...(sys.length ? [h("h3", {}, K("systems")), h("div", { class: "rr-list" }, ...sys)] : []),
				...(fr.length ? [h("h3", {}, K("frequencies")), h("div", { class: "rr-list" }, ...fr)] : []),
				...(rows.length ? [] : [h("p", {}, K("nothing_here"))]));
		}
		return h("div", {}, zipForm, h("p", { class: "small muted" }, K("or_place")),
			h("div", { class: "rr-row" }, field(K("country"), country), field(K("state"), state), field(K("county"), county)), results);
	}

	// --- 3. Choose ---

	// Try an import on the codeplug and take it back: {r, use, over}
	function attempt(run, prof) {
		const m = api.model, s = snapshot(m);
		try {
			const r = run(m);
			return { r, ...overLimits(m, prof, r) };
		} finally {
			restore(m, s);
		}
	}
	// The bars, and whether to go on. measure(): attempt's result, or null for nothing chosen
	function meter(measure) {
		const el = h("div", { class: "rr-room" }), text = h("p", { class: "small", role: "status" });
		let timer = 0;
		const draw = () => {
			const x = measure(), use = x?.use ?? room(api.model);
			el.replaceChildren(...["area", "channels", "zones", "contacts"].map((k) => h("div", { class: use[k].used > use[k].max ? "over" : "" },
				h("span", { class: "small" }, K(`room.${k}`), " ", k === "area" ? `${Math.round(use[k].used / use[k].max * 100)}%` : `${use[k].used}/${use[k].max}`),
				h("meter", { min: 0, max: use[k].max, value: Math.min(use[k].used, use[k].max) }))));
			ok.disabled = !x || x.over.length > 0;
			text.textContent = !x ? K("nothing_ticked") : x.over.length ? K("too_much", { what: x.over.map((k) => K(`room.${k}`)).join(", ") }) : "";
			text.classList.toggle("ed-err", !!x?.over.length);
		};
		return { el: h("div", { class: "rr-meter" }, el, text), draw, soon: () => {
			ok.disabled = true;
			clearTimeout(timer);
			timer = setTimeout(() => el.isConnected && draw(), 150);
		} };
	}
	const tick = (box, some, all) => {
		box.checked = some && all;
		box.indeterminate = some && !all;
	};

	async function chooseSystem(sid) {
		const sys = await loading(() => rr.loadSystem(sid));
		if (!sys) return;
		const wide = profile(sys), have = already(api.model, sys, wide);
		const at = place.at, picked = new Set(startSites(sys, wide, have, place));
		const prof = () => usableProfile(wide, [...picked]);
		const pickOf = (groups) => ({ sites: [...picked], groups: [...groups] });
		const start = startGroups(sys, wide, have, (g) => !attempt((m) => importSystem(m, sys, prof(), pickOf(g)), prof()).over.length);
		const chosen = new Set(start.groups);

		const m = meter(() => (picked.size || (chosen.size && wide.as === "freqs") ? attempt((x) => importSystem(x, sys, prof(), pickOf(chosen)), prof()) : null));
		const why = h("p", { class: "small notice", hidden: true });
		const changed = () => {
			const p = prof();
			why.hidden = !p.why;
			why.textContent = p.why ? K(`note.${p.why}`) : "";
			m.soon();
		};

		const sites = h("div", { class: "rr-list rr-sites" }, ...sortSites(sys.sites.filter(siteUsable), at).map((s) => {
			const km = distanceKm(at, s.at), c = controls(s);
			return h("label", { class: "rr-check" }, box(wide.oneSite ? "radio" : "checkbox", picked.has(s), (on) => {
				if (wide.oneSite) picked.clear();
				if (on) picked.add(s);
				else picked.delete(s);
				changed();
			}), h("span", {}, s.name || `#${s.number ?? s.id}`), h("span", { class: "small muted" }, [s.county, km == null ? "" : K("distance", { mi: Math.round(km / 1.609), km: Math.round(km) }),
				c.marked && wide.as !== "freqs" ? K("controls_n", { n: c.freqs.length }) : K("freqs_n", { n: s.freqs.length })].filter(Boolean).join(" · ")));
		}));
		const usable = sys.groups.filter((g) => groupUsable(g, wide));
		const detail = (g) => [g.id, g.desc !== g.name ? g.desc : "", g.enc === 2 ? K("enc") : g.enc === 1 ? K("enc_some") : "", g.old ? K("old") : ""].filter(Boolean).join(" · ");
		const cats = [...sys.categories, { id: null, name: K("other") }].map((c) => ({ name: c.name, rows: usable.filter((g) => (c.id == null ? !sys.categories.some((x) => x.id === g.cat) : g.cat === c.id)) })).filter((c) => c.rows.length);

		show("pick", [h("p", {}, h("strong", {}, sys.name), " ", h("span", { class: "small muted" }, [sys.type, sys.flavor].filter(Boolean).join(" · "))),
			have.trunk ? h("p", { class: "small notice" }, K("here_already", { name: have.trunk.name })) : null,
			!wide.follow ? h("p", { class: "small notice" }, K("cant_follow")) : wide.may ? h("p", { class: "small notice" }, K("may_follow")) : null, why,
			h("h3", {}, K("sites")), wide.oneSite ? h("p", { class: "small muted" }, K("one_site")) : null, sites,
			...(cats.length ? [h("h3", {}, K("talkgroups")), start.all ? null : h("p", { class: "small notice" }, K("some_ticked")), tree(cats, chosen, detail, () => m.soon())] : []), m.el],
		{ label: K("next"), onBack: () => find(), onNext: () => review(systemName(sys.name), (x, o) => importSystem(x, sys, prof(), { ...pickOf(chosen), drop: o.drop }), prof(),
			{ drop: [...have.groups].filter((id) => ![...chosen].some((g) => g.id === id)).length, onBack: () => again() }) });
		const screen = [...main.childNodes], keep = { label: K("next"), onBack: goBack, onNext: next };
		const again = () => {
			show("pick", screen, keep);
			m.draw();
		};
		changed();
	}

	const boxName = `rr-${Math.random().toString(36).slice(2)}`;
	function box(type, checked, fn) {
		const el = h("input", { type, ...(type === "radio" ? { name: boxName } : {}) });
		el.checked = checked;
		el.addEventListener("change", () => fn(el.checked));
		return el;
	}

	// Categories with a box each, their rows drawn when opened. A row: {name, desc, ...}; chosen: the set of those ticked
	function tree(cats, chosen, detail, changed) {
		const parts = cats.map((c) => {
			const all = box("checkbox", false, (on) => {
				for (const r of c.rows) if (!on) chosen.delete(r);
				// a category's box leaves out what isn't worth a channel; those are ticked one by one
				else if (r.enc !== 2 && !r.old) chosen.add(r);
				if (on && !c.rows.some((r) => chosen.has(r))) for (const r of c.rows) chosen.add(r);
				redraw();
				changed();
			});
			const n = h("span", { class: "small muted" }), rows = h("div", { class: "rr-list" });
			all.setAttribute("aria-label", c.name);
			all.addEventListener("click", (e) => e.stopPropagation());
			let boxes = null;
			const count = () => {
				const k = c.rows.filter((r) => chosen.has(r)).length;
				tick(all, k > 0, k === c.rows.length);
				n.textContent = `${k}/${c.rows.length}`;
			};
			const redraw = () => {
				count();
				boxes?.forEach(([r, b]) => (b.checked = chosen.has(r)));
			};
			const draw = () => {
				if (boxes) return;
				boxes = c.rows.map((r) => [r, box("checkbox", chosen.has(r), (on) => {
					if (on) chosen.add(r);
					else chosen.delete(r);
					count();
					changed();
				})]);
				rows.append(...boxes.map(([r, b]) => h("label", { class: "rr-check" }, b, h("span", {}, r.name || r.desc || String(r.id ?? "")), h("span", { class: "small muted" }, detail(r)))));
			};
			const el = h("details", { ontoggle: () => el.open && draw() }, h("summary", {}, all, h("span", {}, c.name), n), rows);
			count();
			return { c, el, draw, rows };
		});
		const search = h("input", { type: "search", oninput: () => {
			const q = search.value.trim().toLowerCase();
			for (const p of parts) {
				const hit = p.c.rows.map((r) => !q || `${r.name} ${r.desc} ${r.id ?? ""}`.toLowerCase().includes(q));
				p.el.hidden = !hit.some(Boolean);
				if (q && !p.el.hidden) {
					p.draw();
					p.el.open = true;
				}
				[...p.rows.children].forEach((x, i) => (x.hidden = !hit[i]));
			}
		} });
		return h("div", { class: "rr-tree" }, cats.reduce((n, c) => n + c.rows.length, 0) > 15 ? field(K("filter"), search) : null, ...parts.map((p) => p.el));
	}

	// Ordinary frequencies: a place's groups, each read when it is ticked or opened
	function chooseFrequencies(p) {
		const chosen = new Set(), loaded = new Map();
		const sections = () => p.groups.filter((g) => loaded.has(g)).map((g) => ({ name: g.name, rows: loaded.get(g).filter((r) => chosen.has(r)) })).filter((s) => s.rows.length);
		const name = systemName(p.name), prof = { as: "conv" };
		const m = meter(() => (chosen.size ? attempt((x) => importChannels(x, sections(), { zoneName: name }), prof) : null));
		const detail = (r) => [(r.hz / 1e6).toFixed(4), rowUsable(r) ? r.mode : K("mode_no", { mode: r.mode }), r.desc !== r.name ? r.desc : "", r.enc === 2 ? K("enc") : r.enc === 1 ? K("enc_some") : "", r.old ? K("old") : ""].filter(Boolean).join(" · ");
		const items = p.groups.map((g) => {
			const holder = h("div", { class: "rr-group" });
			const load = async (tickAll) => {
				if (loaded.has(g)) return;
				const rows = await loading(() => rr.loadFrequencies(g.id));
				if (!rows) {
					pre();
					return;
				}
				loaded.set(g, rows);
				if (tickAll) for (const r of rows) if (rowUsable(r) && !r.old && r.enc !== 2) chosen.add(r);
				holder.replaceChildren(tree([{ name: g.name, rows }], chosen, detail, () => m.soon()));
				if (!tickAll) holder.querySelector("details").open = true;
				m.soon();
			};
			const pre = () => {
				const b = box("checkbox", false, () => load(true));
				b.setAttribute("aria-label", g.name);
				b.addEventListener("click", (e) => e.stopPropagation());
				const el = h("details", { ontoggle: () => el.open && load(false) }, h("summary", {}, b, h("span", {}, g.name), g.cat && g.cat !== g.name ? h("span", { class: "small muted" }, g.cat) : null));
				holder.replaceChildren(el);
			};
			pre();
			return holder;
		});
		const screen = [h("p", {}, h("strong", {}, p.name)), h("p", { class: "small muted" }, K("groups_help")), h("div", { class: "rr-tree" }, ...items), m.el];
		const draw = () => {
			show("pick", screen, { label: K("next"), onBack: () => find(), onNext: () => review(name, (x, o) => importChannels(x, sections(), { zoneName: name, hamTx: o.hamTx }), prof,
				{ ham: [...chosen].filter((r) => rowUsable(r) && mayTransmit(r)).length, onBack: draw }) });
			m.draw();
		};
		draw();
	}

	// --- 4. Review ---

	function review(name, run, prof, { drop = 0, ham = 0, onBack }) {
		const o = { drop: false, hamTx: ham > 0 };
		const text = h("div", {});
		const draw = () => {
			const x = attempt((m) => run(m, o), prof), { r } = x;
			ok.disabled = x.over.length > 0;
			const extra = o.hamTx ? K("listen_ham", { n: ham }) : K("listen");
			text.replaceChildren(...[h("p", {}, h("strong", {}, r.name), " ", r.counts.controls ? h("span", { class: "small muted" }, `${K("sites_n", { n: r.counts.sites })} · ${K("controls_n", { n: r.counts.controls })}`) : null),
				r.updated ? h("p", {}, K("updates")) : null, h("p", {}, K("adds", r.counts)), h("p", {}, extra),
				r.notes.length ? h("ul", { class: "small" }, ...r.notes.map((n) => h("li", {}, K(`note.${n.code}`, { n: n.n })))) : null].filter(Boolean));
		};
		const check = (key, n, k) => h("label", { class: "rr-check" }, box("checkbox", o[k], (on) => {
			o[k] = on;
			draw();
		}), h("span", {}, K(key, { n })));
		show("review", [text, ham ? check("ham_tx", ham, "hamTx") : null, drop ? check("drop", drop, "drop") : null], { label: K("import"), onBack, onNext: () => {
			let r = null;
			api.change(K("title"), () => {
				r = run(api.model, o);
			});
			const done = K("imported", { ...r.counts, name: r.name });
			api.say(done, "ok");
			find(done);
		} });
		draw();
	}

	signIn();
}
