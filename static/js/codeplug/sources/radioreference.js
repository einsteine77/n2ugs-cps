// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// RadioReference's database through its API, as a source of trunked systems. The API sends no CORS headers and wants an
// application key, so calls go through N2UGS's relay (server/rr-relay). Members sign in with their own account and need
// their own Premium subscription: the username and password stay in this object until forget(), and go only to the relay.
//
// What comes out is plain: places, lists of systems ({sid, name, city, type}) and of
// frequency groups, one system as loadSystem says, and a group's frequencies as loadFrequencies says. What a
// system becomes in the codeplug is rrsystem.js's.

export const RELAY = "https://rr.flashmydm32.com/";
// The relay to use: another only for a page on the developer's own computer, and only one there too
export function relayUrl() {
	const own = /^(localhost|127\.0\.0\.1)$/;
	try {
		if (!own.test(globalThis.location.hostname)) return RELAY;
		const u = new URL(globalThis.localStorage.getItem("n2ugs-rr-relay"));
		return own.test(u.hostname) ? u.href : RELAY;
	} catch {
		return RELAY;
	}
}
export const PREMIUM = "https://www.radioreference.com/premium/";
export const US = 1;	// RadioReference's number for the United States, the only country with ZIP codes

export class SourceError extends Error {
	constructor(code) {
		super(code);
		this.code = code;
	}
}

// --- SOAP answers: XML into plain values ---

const NAMED = { lt: "<", gt: ">", amp: "&", quot: '"', apos: "'", nbsp: " " };
const chr = (n) => (n > 0 && n <= 0x10FFFF ? String.fromCodePoint(n) : "");
const unxml = (s) => s.replace(/&(?:#x([0-9a-f]+)|#(\d+)|(\w+));/gi, (all, x, d, n) => (x ? chr(parseInt(x, 16)) : d ? chr(Number(d)) : NAMED[n] ?? all));
// RadioReference's own text holds HTML entities now and then ("Fire &amp; EMS" escaped twice)
const text = (s) => unxml(unxml(s)).replace(/\s+/g, " ").trim();
const local = (s) => s.replace(/^.*:/, "");

// The answer of one call: strings, null, arrays and objects of them
export function parseSoap(source) {
	const root = { name: "", attrs: "", kids: [], text: "" };
	const ids = new Map(), stack = [root];
	const re = /<!--[\s\S]*?-->|<!\[CDATA\[([\s\S]*?)\]\]>|<\?[\s\S]*?\?>|<![^>]*>|<(\/?)([\w:.-]+)((?:[^>"']|"[^"]*"|'[^']*')*?)(\/?)>|([^<]+)/g;
	for (const m of String(source).matchAll(re)) {
		const top = stack[stack.length - 1];
		if (m[6] != null) top.text += unxml(m[6]);
		else if (m[1] != null) top.text += m[1];
		else if (m[3] == null) continue;
		else if (m[2]) {
			if (stack.length > 1) stack.pop();
		} else {
			const el = { name: local(m[3]), attrs: m[4], kids: [], text: "" };
			top.kids.push(el);
			const id = /\sid\s*=\s*["']([^"']*)/.exec(m[4]);
			if (id) ids.set(id[1], el);
			if (!m[5]) stack.push(el);
		}
	}
	const value = (el, depth = 0) => {
		if (depth > 40) return null;
		const ref = /\shref\s*=\s*["']#([^"']*)/.exec(el.attrs);
		if (ref) return ids.has(ref[1]) ? value(ids.get(ref[1]), depth + 1) : null;
		if (/\snil\s*=\s*["'](?:true|1)|:nil\s*=\s*["'](?:true|1)/.test(el.attrs)) return null;
		if (/arrayType\s*=|:Array["']/.test(el.attrs) || (el.kids.length && el.kids.every((k) => k.name === "item"))) return el.kids.map((k) => value(k, depth + 1));
		if (el.kids.length) return Object.fromEntries(el.kids.map((k) => [k.name, value(k, depth + 1)]));
		return text(el.text);
	};
	const find = (el) => {
		if (el.name === "Body") {
			const res = el.kids.find((k) => /Response$/.test(k.name));
			return res ? res.kids[0] ?? null : undefined;
		}
		for (const k of el.kids) {
			const r = find(k);
			if (r !== undefined) return r;
		}
		return undefined;
	};
	const res = find(root);
	if (res === undefined) throw new SourceError("bad_answer");
	return res === null ? null : value(res);
}

const list = (v) => (Array.isArray(v) ? v.filter((x) => x && typeof x === "object") : []);
const int = (v) => (/^-?\d+$/.test(String(v ?? "").trim()) ? Number(v) : null);
const hex = (v, max) => {
	const s = String(v ?? "").trim().replace(/^(0x|\$)/i, "");
	const n = /^[0-9a-f]{1,6}$/i.test(s) ? parseInt(s, 16) : null;
	return n != null && n <= max ? n : null;
};
// MHz as text to Hz, exactly
export function mhzToHz(v) {
	const m = /^(\d{1,4})(?:\.(\d{1,8}))?$/.exec(String(v ?? "").trim());
	const hz = m ? Number(m[1]) * 1e6 + Math.round(Number(`0.${m[2] ?? 0}`) * 1e6) : 0;
	return hz > 0 ? hz : 0;
}
const degrees = (lat, lon) => {
	const a = Number(lat), b = Number(lon);
	return Number.isFinite(a) && Number.isFinite(b) && (a || b) && Math.abs(a) <= 90 && Math.abs(b) <= 180 ? { lat: a, lon: b } : null;
};
export function distanceKm(a, b) {
	if (!a || !b) return null;
	const r = Math.PI / 180, s = (x) => Math.sin(x / 2) ** 2;
	return 12742 * Math.asin(Math.sqrt(Math.min(1, s((b.lat - a.lat) * r) + Math.cos(a.lat * r) * Math.cos(b.lat * r) * s((b.lon - a.lon) * r))));
}

// Whether a subscription's end ("MM-DD-YYYY", "YYYY-MM-DD") has passed; anything else (a feed provider's) is no reason
// to stop: RadioReference refuses the next call itself then
export function expired(s, now = new Date()) {
	const us = /^(\d{1,2})[-/](\d{1,2})[-/](\d{4})/.exec(String(s ?? "")), iso = /^(\d{4})-(\d{1,2})-(\d{1,2})/.exec(String(s ?? ""));
	const d = us ? new Date(us[3], us[1] - 1, Number(us[2]) + 1) : iso ? new Date(iso[1], iso[2] - 1, Number(iso[3]) + 1) : null;
	return d != null && d < now;
}

// --- The member's session ---

export class RadioReference {
	#user = "";
	#pass = "";
	#token = null;
	#names = null;
	#modes = null;

	constructor({ url = relayUrl(), fetch: f = (...a) => globalThis.fetch(...a) } = {}) {
		this.url = url;
		this.fetch = f;
	}

	get signedIn() {
		return this.#token != null;
	}

	// The username and password out of memory
	forget() {
		this.#user = this.#pass = "";
		this.#token = this.#names = this.#modes = null;
	}

	async #call(call, ...args) {
		let r, body;
		try {
			r = await this.fetch(this.url, {
				method: "POST", credentials: "omit", referrerPolicy: "origin", cache: "no-store", headers: { "Content-Type": "application/json" },
				body: JSON.stringify({ call, args, user: this.#user, pass: this.#pass, ...(this.#token ? { token: this.#token } : {}) }),
			});
			body = await r.text();
		} catch {
			throw new SourceError("offline");
		}
		if (!r.ok) {
			let code = "";
			try {
				code = JSON.parse(body).error;
			} catch { /* not the relay's words */ }
			throw new SourceError(["sign_in", "premium", "too_many", "expired", "no_answer", "not_ready", "app_key"].includes(code) ? code : "upstream");
		}
		return { value: parseSoap(body), token: r.headers.get("X-RR-Token") };
	}

	// Throws SourceError: "sign_in", "premium", "too_many", "offline", ...
	async signIn(user, pass) {
		this.forget();
		this.#user = String(user).trim();
		this.#pass = String(pass);
		try {
			const { value, token } = await this.#call("signin");
			if (expired(value?.subExpireDate)) throw new SourceError("premium");
			if (!token) throw new SourceError("bad_answer");
			this.#token = token;
			return { until: value?.subExpireDate || "" };
		} catch (e) {
			this.forget();
			throw e;
		}
	}

	async get(call, ...args) {
		return (await this.#call(call, ...args)).value;
	}

	// RadioReference's words for its type, flavor and voice numbers, read once. Without them a system still imports by
	// what its details say, so a failure here is no reason to stop
	async #words() {
		if (!this.#names) {
			const [types, flavors, voices] = await Promise.all(["types", "flavors", "voices"].map((c) => this.get(c).catch((e) => {
				if (["expired", "too_many", "sign_in"].includes(e.code)) throw e;
				return [];
			})));
			const row = (xs, ...keys) => new Map(list(xs).map((x) => [keys.map((k) => x[k]).join(), Object.values(x).at(-1) ?? ""]));
			this.#names = { type: row(types, "sType"), flavor: row(flavors, "sType", "sFlavor"), voice: row(voices, "sType", "sVoice") };
		}
		return this.#names;
	}

	async #systems(xs) {
		const w = await this.#words();
		return list(xs).filter((s) => int(s.sid)).map((s) => ({ sid: int(s.sid), name: s.sName || `#${s.sid}`, city: s.sCity || "", ...this.#type(w, s) }));
	}

	#type(w, s) {
		return { type: w.type.get(String(s.sType)) ?? "", flavor: w.flavor.get(`${s.sType},${s.sFlavor}`) ?? "", voice: w.voice.get(`${s.sType},${s.sVoice}`) ?? "" };
	}

	async countries() {
		return list(await this.get("countries")).map((c) => ({ id: int(c.coid), name: c.countryName }));
	}

	async states(coid) {
		return list((await this.get("country", coid))?.stateList).map((s) => ({ id: int(s.stid), name: s.stateName }));
	}

	// A place's frequency groups: [{id, name, cat}], and its agencies, which have groups of their own: [{id, name}]
	#groups(x) {
		return list(x?.cats).flatMap((c) => list(c.subcats).map((s) => ({ id: int(s.scid), name: s.scName || c.cName || "", cat: c.cName || "" }))).filter((s) => s.id);
	}

	#agencies(x) {
		return list(x?.agencyList).map((a) => ({ id: int(a.aid), name: a.aName || "" })).filter((a) => a.id);
	}

	async agency(aid) {
		const a = await this.get("agency", aid);
		return { name: a?.agencyName ?? "", groups: this.#groups(a) };
	}

	// A state: its counties, and what RadioReference lists for the whole state
	async state(stid) {
		const s = await this.get("state", stid);
		return { name: s?.stateName ?? "", counties: list(s?.countyList).map((c) => ({ id: int(c.ctid), name: c.countyName })), groups: [], agencies: this.#agencies(s), systems: await this.#systems(s?.trsList) };
	}

	async county(ctid) {
		const c = await this.get("county", ctid);
		return { name: c?.countyName ?? "", stid: int(c?.stid), groups: this.#groups(c), agencies: this.#agencies(c), systems: await this.#systems(c?.trsList) };
	}

	// A US ZIP code: where it is, and its county's systems
	async zip(code) {
		const z = await this.get("zip", Number(code));
		if (!int(z?.ctid)) throw new SourceError("no_zip");
		return { at: degrees(z.lat, z.lon), city: z.city ?? "", ...(await this.county(int(z.ctid))) };
	}

	// A group's frequencies: [{hz, txHz (0: the same), name, desc, tone, cc, tg, slot, mode, enc (0-2), tag, old}]
	async loadFrequencies(scid) {
		this.#modes ??= new Map(list(await this.get("modes")).map((m) => [String(m.mode), m.modeName]));
		return list(await this.get("frequencies", scid)).map((f) => {
			const tag = list(f.tags).map((x) => x.tagDescr).filter(Boolean).join(", "), n = (v, lo, hi) => (int(v) >= lo && int(v) <= hi ? int(v) : null);
			return { hz: mhzToHz(f.out), txHz: mhzToHz(f.in), name: f.alpha || "", desc: f.descr || "", tone: f.tone || "", cc: n(f.colorCode || null, 0, 15),
				tg: n(f.tg, 1, 0xFFFFFF), slot: n(f.slot, 1, 2), mode: this.#modes.get(String(f.mode)) ?? (/^\d+$/.test(f.mode ?? "") ? "?" : f.mode ?? "?"),
				enc: n(f.enc, 0, 2) ?? 0, tag, old: /deprecated/i.test(tag), sort: int(f.sort) ?? 0 };
		}).filter((f) => f.hz).sort((a, b) => a.sort - b.sort);
	}

	// One system whole:
	//   {sid, name, city, type, flavor, voice, wacn, sysid, model, sites, categories, groups}
	//   sites: {id, number, rfss, name, county, nac, ran, at, tdma, freqs: [{hz, lcn, control, cc, chan}]}
	//   groups: {id, name, desc, cat, tag, enc (0 none, 1 some calls, 2 all), tdma, analog, old (deprecated)}
	async loadSystem(sid) {
		const [d, sites, cats, groups, w] = await Promise.all([this.get("system", sid), this.get("sites", sid), this.get("categories", sid), this.get("talkgroups", sid), this.#words()]);
		if (!d || typeof d !== "object" || !d.sName) throw new SourceError("no_system");
		return plainSystem(sid, d, sites, cats, groups, this.#type(w, d));
	}
}

export function plainSystem(sid, d, sites, cats, groups, type) {
	const ids = list(d.sysid);
	const pick = (k) => ids.map((x) => x[k]).find((v) => v) ?? "";
	return {
		sid, name: d.sName, city: d.sCity ?? "", ...type,
		wacn: hex(pick("wacn"), 0xFFFFF), sysid: hex(pick("sysid"), 0xFFFF), sysidText: pick("sysid"), model: pick("model"),
		sites: list(sites).map((s) => ({
			id: int(s.siteId), number: int(s.siteNumber), rfss: int(s.rfss), name: s.siteDescr || s.siteLocation || "", county: s.siteCt || "",
			nac: hex(s.nac, 0xFFF) || null, ran: int(s.ran) >= 1 && int(s.ran) <= 63 ? int(s.ran) : null, at: degrees(s.lat, s.lon), tdma: s.tdma_cc === "1",
			freqs: list(s.siteFreqs).map((f) => ({
				hz: mhzToHz(f.freq), lcn: int(f.lcn) >= 1 ? int(f.lcn) : null,
				// "d": the control channel in use now, "a": one it may move to; a page's CSV writes "c"
				control: /^[acd]/i.test(String(f.use ?? "").trim()),
				cc: int(f.colorCode) >= 0 && int(f.colorCode) <= 15 ? int(f.colorCode) : null, chan: int(f.ch_id),
			})).filter((f) => f.hz),
		})),
		categories: list(cats).map((c) => ({ id: int(c.tgCid), name: c.tgCname ?? "", sort: int(c.tgSort) ?? 0 })).sort((a, b) => a.sort - b.sort),
		groups: list(groups).map((g) => {
			const mode = String(g.tgMode ?? ""), tag = list(g.tags).map((x) => x.tagDescr).filter(Boolean).join(", ");
			const enc = int(g.enc);
			return {
				id: int(g.tgDec), name: g.tgAlpha || "", desc: g.tgDescr || "", cat: int(g.tgCid), tag, sort: int(g.tgSort) ?? 0,
				enc: enc === 1 || enc === 2 ? enc : /E/.test(mode) ? 2 : /e/.test(mode) ? 1 : 0, tdma: /^T/i.test(mode), analog: /^A/i.test(mode), old: /deprecated/i.test(tag),
			};
		}).filter((g) => g.id > 0).sort((a, b) => a.sort - b.sort),
	};
}
