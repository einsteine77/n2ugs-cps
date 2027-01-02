// SPDX-License-Identifier: MIT
// Copyright (c) 2026 N2UGS
// RepeaterBook's Export API for the installed editor, on the terms RepeaterBook approved for it (App #206): each user's
// own app-bound token (rbuapp_), U.S. amateur repeaters, one state and one county a search, started by hand, at most
// 200 results; one request at a time, 10 seconds apart, 60 per UTC day; Retry-After honored, nothing retried. It runs
// in the main process: the token goes to www.repeaterbook.com alone, never back to the page, and never into an error or
// a log. The approval is this app's: a fork needs its own (https://www.repeaterbook.com/wiki/doku.php?id=api).
"use strict";
const fs = require("fs");
const https = require("https");

const GAP_MS = 10e3, DAY_MAX = 60, RESULTS_MAX = 200, TIMEOUT_MS = 30e3, BYTES_MAX = 8 << 20, BACKOFF_MS = 60e3;
// The 50 states and DC: RepeaterBook's state_id
const STATES = new Set(("01 02 04 05 06 08 09 10 11 12 13 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31 32 33 34 35 36 37 38 39 " +
	"40 41 42 44 45 46 47 48 49 50 51 53 54 55 56").split(" "));
const BANDS = [[144, 148], [222, 225], [420, 450]];	// MHz: the U.S. amateur bands this radio has
const FIELDS = ["State ID", "Rptr ID", "Frequency", "Input Freq", "PL", "TSQ", "Nearest City", "Landmark", "County", "Callsign", "Use",
	"Operational Status", "FM Analog", "FM Bandwidth", "DMR", "DMR Color Code", "D-Star", "NXDN", "APCO P-25", "P-25 NAC", "M17", "M17 CAN",
	"System Fusion", "YSF DG ID Uplink", "YSF DG IS Downlink", "YSF DG ID Downlink"];

const tokenOk = (s) => typeof s === "string" && /^rbuapp_[A-Za-z0-9_-]{8,240}$/.test(s);
// A name and nothing else: % and _ are wildcards there, and would widen a search past its county
const countyOk = (s) => typeof s === "string" && s.length <= 60 && /^\p{L}[\p{L} .'’-]*$/u.test(s);
const countyKey = (s) => String(s ?? "").normalize("NFD").replace(/\p{M}/gu, "").toLowerCase().replace(/[^a-z ]/g, "").replace(/\bsaint\b/g, "st")
	.replace(/ (county|parish|borough|census area|municipality|city and borough)$/, "").replace(/ /g, "");

// The same county: an independent city with or without "City", but where a county of the state has its name too
const TWINS = new Set(["24baltimore", "29stlouis", "51fairfax", "51franklin", "51richmond", "51roanoke"]);
const sameCounty = (state, a, b) => {
	const bare = (k) => k.replace(/(.)city$/, "$1");
	return a === b || (bare(a) === bare(b) && !TWINS.has(state + bare(a)));
};

// One GET: {status, retryAfter, body}. Node's client follows no redirect and uses no proxy; certificates are checked
// whatever the environment says. mod and base: a test's own server
function transport(mod = https, base = { hostname: "www.repeaterbook.com" }) {
	return (path, headers) => new Promise((done, fail) => {
		const req = mod.request({ ...base, path, method: "GET", headers, rejectUnauthorized: true }, (res) => {
			const parts = [];
			let n = 0;
			res.on("data", (b) => {
				n += b.length;
				if (n > BYTES_MAX) req.destroy(new Error("too large"));
				else parts.push(b);
			});
			res.on("error", fail);
			res.on("end", () => done({ status: res.statusCode, retryAfter: res.headers["retry-after"], check: res.headers["cf-mitigated"] === "challenge", body: Buffer.concat(parts).toString("utf8") }));
		});
		const timer = setTimeout(() => req.destroy(new Error("timeout")), TIMEOUT_MS);
		req.on("close", () => clearTimeout(timer));
		req.on("error", fail);
		req.end();
	});
}

// When a Retry-After ends: seconds or a date; a minute when it can't be read
function retryAt(v, now) {
	const s = String(v ?? "").trim();
	if (/^\d+$/.test(s)) return now + Number(s) * 1000;
	const d = Date.parse(s);
	return s && d > now ? d : now + BACKOFF_MS;
}

// What a refusal means: from RepeaterBook's error code when it gives one, else from the status
function refusal(status, body) {
	let text = "";
	try {
		const j = JSON.parse(body);
		text = JSON.stringify([j.error, j.code, j.error_code, j.message, j.status]);
	} catch { /* no JSON: the status says it */ }
	if (/ua_mismatch|auth_scope_denied/.test(text)) return "app";
	if (/auth_(missing|invalid|inactive|revoked)/.test(text)) return "token";
	if (/rate_limited/.test(text) || status === 429) return "limited";
	if (status >= 300 && status < 400) return "redirect";
	if (status === 400) return "place";
	if (status === 401) return "token";
	if (status === 403) return "app";
	return "server";
}

// What RepeaterBook answered, in its own words, for a report: "HTTP 403 · ua_mismatch · …". Never a token
function answerText({ status, check, body }) {
	const said = [];
	const add = (x) => {
		if (typeof x === "string" || typeof x === "number") said.push(String(x));
		else if (x && typeof x === "object") ["code", "error", "error_code", "message", "reason", "detail"].forEach((k) => add(x[k]));
	};
	try {
		add(JSON.parse(body));
	} catch {
		said.push(check || /just a moment|verifying your connection|challenge-platform/i.test(body) ? "bot check page" : /<html|<!doctype/i.test(body) ? "web page" : "no JSON");
	}
	return [`HTTP ${status}`, ...new Set(said)].join(" · ").replace(/\b(rbuapp|app)_[\w-]+/g, "[token]").replace(/\s+/g, " ").slice(0, 300);
}

// opts: {version, file (where the limits and the encrypted token are kept), secrets: {available(), encrypt(text) and
// decrypt(base64)}, request (transport()), now()}
function createClient({ version, file, secrets, request = transport(), now = Date.now }) {
	let s = {}, token = null, busy = false;
	try {
		s = JSON.parse(fs.readFileSync(file, "utf8")) ?? {};
	} catch { /* the first start */ }
	if (s.token) {
		try {
			const x = secrets.decrypt(s.token);
			if (tokenOk(x)) token = x;
		} catch { /* another user's, or the system's key is gone: asked for again */ }
	}
	const save = () => {
		fs.writeFileSync(`${file}.new`, JSON.stringify(s), { mode: 0o600 });
		fs.renameSync(`${file}.new`, file);
	};
	const today = () => new Date(now()).toISOString().slice(0, 10);
	const used = () => (s.day === today() ? Number(s.count) || 0 : 0);
	// {error, until} when nothing may be sent now. A clock set back never waits longer than the gap
	const hold = () => {
		const at = now(), next = Math.min((s.last || 0) + GAP_MS, at + GAP_MS);
		if (s.blocked > at) return { error: "limited", until: s.blocked };
		if (used() >= DAY_MAX) return { error: "day", until: Date.parse(`${today()}T00:00:00Z`) + 864e5 };
		return s.last && next > at ? { error: "wait", until: next } : null;
	};
	const status = () => ({ token: !!token, kept: !!(token && s.token), left: DAY_MAX - used(), until: hold()?.until ?? 0 });

	return {
		status,
		// The user's token, kept encrypted by the system; where it can't be, until the app closes
		setToken(text) {
			const x = String(text ?? "").trim();
			if (!tokenOk(x)) return { error: /^app_/.test(x) ? "shared" : "format", ...status() };
			token = x;
			delete s.token;
			if (secrets.available()) s.token = secrets.encrypt(x);
			save();
			return status();
		},
		forget() {
			token = null;
			delete s.token;
			save();
			return status();
		},
		// {rows, more} or {error, until}, with status()
		async search(q) {
			const state = q?.state, county = typeof q?.county === "string" ? q.county.trim() : "";
			if (!STATES.has(state) || !countyOk(county) || !countyKey(county)) return { error: "place", ...status() };
			if (!token) return { error: "token", ...status() };
			if (busy) return { error: "busy", ...status() };
			const no = hold();
			if (no) return { ...status(), ...no };
			busy = true;
			try {
				// counted before it is sent, and kept: closing the app doesn't give a search back
				Object.assign(s, { count: used() + 1, day: today(), last: now() });
				save();
				const plain = county.replace(/ (county|parish|borough)$/i, "").replace(/’/g, "'");
				let r;
				try {
					r = await request(`/api/export.php?${new URLSearchParams({ state_id: state, county: plain })}`,
						{ "X-RB-App-Token": token, "User-Agent": `N2UGS-CPS/${version}`, Accept: "application/json" });
				} catch {
					return { ...status(), error: "offline" };
				} finally {
					s.last = now();
				}
				const refused = r.status === 200 ? null : refusal(r.status, r.body);
				if (refused === "limited" || (refused && r.retryAfter != null)) s.blocked = retryAt(r.retryAfter, now());
				save();
				if (refused) return { ...status(), error: refused, answer: answerText(r) };
				let j;
				try {
					j = JSON.parse(r.body);
				} catch {
					return { ...status(), error: "server", answer: answerText(r) };
				}
				if (!Array.isArray(j?.results)) {
					if (Number(j?.count) === 0) return { ...status(), rows: [], more: false };
					const error = refusal(200, r.body);
					if (error === "limited") {
						s.blocked = retryAt(r.retryAfter, now());
						save();
					}
					return { ...status(), error, answer: answerText(r) };
				}
				// this county's alone, whatever came back
				const all = j.results.filter((x) => x && typeof x === "object"), key = countyKey(county);
				const here = all.filter((x) => String(x["State ID"] ?? "").padStart(2, "0") === state && String(x.County ?? "").split(/[,/;]/).some((c) => sameCounty(state, countyKey(c), key)));
				if (all.length && !here.length) return { ...status(), error: "county" };
				const fit = here.filter((x) => BANDS.some(([a, b]) => Number(x.Frequency) >= a && Number(x.Frequency) <= b));
				return { ...status(), more: fit.length > RESULTS_MAX, rows: fit.slice(0, RESULTS_MAX)
					.map((x) => Object.fromEntries(FIELDS.filter((f) => x[f] != null).map((f) => [f, String(x[f]).slice(0, 120)]))) };
			} finally {
				busy = false;
			}
		},
	};
}

module.exports = { createClient, transport, STATES };
