// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Authorize with RepeaterBook (OAuth, PKCE S256, scope programming.import) and its callsign lookup, for the web editor:
// https://www.repeaterbook.com/wiki/doku.php?id=api#browser_radio_programming. The browser talks to RepeaterBook
// directly: no proxy, no shared secret, no refresh token. The access token lives in memory, 15 minutes at most. One
// callsign in one state a lookup, started by hand, 10 seconds apart, 60 a UTC day; Retry-After honored, nothing retried.

export const GAP_MS = 10e3, DAY_MAX = 60, TOKEN_MS = 900e3, ROWS_MAX = 10, BACKOFF_MS = 60e3, TIMEOUT_MS = 30e3;
const LIMITS = "rb-limits", ATTEMPT = "rb-attempt";
const FIELDS = ["callsign", "city", "receive_mhz", "transmit_mhz", "tx_tone", "rx_tone", "url"];

const base64url = (bytes) => btoa(String.fromCharCode(...bytes)).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
const random = () => base64url(crypto.getRandomValues(new Uint8Array(32)));
export const challenge = async (verifier) => base64url(new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode(verifier))));

export const callsignOk = (s) => typeof s === "string" && /^[A-Z0-9]{3,10}$/.test(s);
export const stateOk = (s) => typeof s === "string" && /^(\d\d|CA\d\d)$/.test(s);
export const attemptOk = (s) => typeof s === "string" && /^[A-Za-z0-9_-]{43}$/.test(s);
export const newAttempt = random;

const json = (s) => {
	try {
		return JSON.parse(s);
	} catch {
		return null;
	}
};
// One POST, as the guide asks: no cookies, no redirect followed, nothing cached
const post = (send, url, init) => send(url, { ...init, method: "POST", mode: "cors", credentials: "omit", redirect: "error", cache: "no-store", referrerPolicy: "no-referrer", signal: AbortSignal.timeout(TIMEOUT_MS) });

// The address to send the user to. state and verifier are new each time and kept for this window alone
export async function begin({ config, redirect, attempt, session }) {
	const state = random(), verifier = random();
	session.setItem(ATTEMPT, JSON.stringify({ state, verifier, attempt }));
	return `${config.BASE}/oauth/authorize.php?${new URLSearchParams({ response_type: "code", client_id: config.CLIENT_ID, redirect_uri: redirect,
		scope: "programming.import", state, code_challenge: await challenge(verifier), code_challenge_method: "S256" })}`;
}

// The way back: {attempt, token, ms} or {attempt, error}. What was kept is used up first, whatever came back
export async function finish({ config, redirect, query, session, send }) {
	const kept = json(session.getItem(ATTEMPT));
	session.removeItem(ATTEMPT);
	const q = new URLSearchParams(query), one = (k) => (q.getAll(k).length === 1 ? q.get(k) : "");
	if (!kept || !attemptOk(kept.attempt) || !kept.state || one("state") !== kept.state) return { error: "state" };
	const { attempt } = kept;
	if (q.has("error")) return { attempt, error: one("error") === "access_denied" ? "denied" : "server" };
	if (!one("code")) return { attempt, error: "server" };
	try {
		const r = await post(send, `${config.BASE}/oauth/token.php`, { body: new URLSearchParams({ grant_type: "authorization_code", client_id: config.CLIENT_ID,
			code: one("code"), redirect_uri: redirect, code_verifier: kept.verifier }) });
		const j = json(await r.text());
		// the token address doesn't show the browser its Retry-After, only the answer's retry_after
		if (r.status === 429) return { attempt, error: "limited", retry: j?.retry_after ?? r.headers.get("Retry-After") };
		if (!r.ok) return { attempt, error: r.status === 403 ? "app" : "server" };
		const token = j?.access_token;
		if (typeof token !== "string" || !/^[\x21-\x7E]{8,4096}$/.test(token) || (j.token_type != null && !/^bearer$/i.test(j.token_type))) return { attempt, error: "server" };
		const s = Number(j.expires_in);
		return { attempt, token, ms: s > 0 ? Math.min(s * 1000, TOKEN_MS) : TOKEN_MS };
	} catch {
		return { attempt, error: "offline" };
	}
}

// When a Retry-After ends: seconds or a date; a minute when it can't be read (or the browser isn't shown it)
function retryAt(v, now) {
	const s = String(v ?? "").trim();
	if (/^\d+$/.test(s)) return now + Number(s) * 1000;
	const d = Date.parse(s);
	return s && d > now ? d : now + BACKOFF_MS;
}

// Holds the token and asks for listings. store: where the counts are kept (localStorage), never a token or a result.
// lock(f): runs f with no other tab's lookup at the same time, or gives null
export function createClient({ config, store, send, now = Date.now, lock = (f) => f() }) {
	let token = "", until = 0, attempt = newAttempt(), busy = false;
	const load = () => json(store.getItem(LIMITS)) ?? {};
	const save = (s) => store.setItem(LIMITS, JSON.stringify(s));
	const today = () => new Date(now()).toISOString().slice(0, 10);
	const used = (s) => (s.day === today() ? Number(s.count) || 0 : 0);
	const live = () => {
		if (token && now() >= until) token = "";
		return !!token;
	};
	// {error, until} when nothing may be sent now. A clock set back never waits longer than the gap
	const hold = (s) => {
		const at = now(), next = Math.min((s.last || 0) + GAP_MS, at + GAP_MS);
		if (s.blocked > at) return { error: "limited", until: s.blocked };
		if (used(s) >= DAY_MAX) return { error: "day", until: Date.parse(`${today()}T00:00:00Z`) + 864e5 };
		return s.last && next > at ? { error: "wait", until: next } : null;
	};
	const status = () => {
		const s = load();
		return { ready: !!config.CLIENT_ID, token: live(), ends: token ? until : 0, attempt, left: DAY_MAX - used(s), until: hold(s)?.until ?? 0, blocked: s.blocked > now() ? s.blocked : 0 };
	};
	const forget = () => {
		token = "";
		attempt = newAttempt();	// a sign-in still open in its window no longer counts
		return status();
	};

	async function ask(state, callsign) {
		const s = load(), no = hold(s);
		if (no) return { ...status(), ...no };
		// counted before it is sent, and kept: loading the page again doesn't give a lookup back
		save({ ...s, count: used(s) + 1, day: today(), last: now() });
		let r, text;
		try {
			r = await post(send, `${config.BASE}/api/programming.php?${new URLSearchParams({ client_id: config.CLIENT_ID })}`,
				{ headers: { Authorization: `Bearer ${token}`, "Content-Type": "application/json" }, body: JSON.stringify({ state_id: state, callsign }) });
			text = await r.text();
		} catch {
			return { ...status(), error: "offline" };
		} finally {
			save({ ...load(), last: now() });
		}
		const j = json(text), wait = r.headers.get("Retry-After") ?? j?.retry_after;
		if (r.status === 429 || (!r.ok && wait != null)) save({ ...load(), blocked: retryAt(wait, now()) });
		if (r.status === 401 || r.status === 403) forget();
		if (!r.ok) return { ...status(), error: { 400: "call", 401: "token", 403: "app", 422: "call", 429: "limited" }[r.status] ?? "server", answer: `HTTP ${r.status}` };
		const all = Array.isArray(j) ? j : j?.results;
		if (!Array.isArray(all)) return { ...status(), error: "server", answer: "HTTP 200" };	// never "nothing found" for an answer we can't read
		const rows = all.filter((x) => x && typeof x === "object" && String(x.callsign ?? "").trim().toUpperCase() === callsign).slice(0, ROWS_MAX)
			.map((x) => Object.fromEntries(FIELDS.filter((f) => typeof x[f] === "string" || typeof x[f] === "number").map((f) => [f, String(x[f]).slice(0, 300)])));
		return { ...status(), rows, credit: typeof j.attribution === "string" ? j.attribution.slice(0, 200) : "" };
	}

	return {
		status,
		forget,
		// What the callback brought. True when it was this page's own sign-in
		take(m) {
			if (m?.attempt !== attempt) return false;
			attempt = newAttempt();
			if (m.error === "limited") save({ ...load(), blocked: retryAt(m.retry, now()) });
			if (typeof m.token !== "string" || !m.token) return true;
			token = m.token;
			until = now() + Math.min(Number(m.ms) || 0, TOKEN_MS);
			return true;
		},
		// {rows, credit} or {error, until, answer}, with status()
		async search(state, callsign) {
			if (!stateOk(state) || !callsignOk(callsign)) return { ...status(), error: "call" };
			if (!config.CLIENT_ID) return { ...status(), error: "app" };
			if (!live()) return { ...status(), error: "token" };
			if (busy) return { ...status(), error: "busy" };
			busy = true;
			try {
				return await lock(() => ask(state, callsign)) ?? { ...status(), error: "busy" };
			} finally {
				busy = false;
			}
		},
	};
}
