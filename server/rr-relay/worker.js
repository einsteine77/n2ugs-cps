// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The RadioReference relay: a Cloudflare Worker between the codeplug editor and RadioReference's SOAP API, which sends
// no CORS headers and wants an application key that mustn't be on a public page. It knows a fixed list of read calls,
// builds their SOAP itself, and passes the member's own sign-in along. It stores and logs nothing. See README.md.
//
// POST / with JSON {call, args: [numbers], user, pass, token}. "signin" needs no token; its answer carries one in
// X-RR-Token, good for two hours with that same sign-in, which the other calls need: so passwords can be tried only
// through signin, which is the call limited most. The answer is RadioReference's XML, or JSON {error: code}.

const API = "https://api.radioreference.com/soap2/index.php";
const NS = "http://api.radioreference.com/soap2";
const API_VERSION = "18";
const TOKEN_MS = 2 * 60 * 60 * 1000;
const BODY_MAX = 4096, ANSWER_MAX = 24 * 1024 * 1024, TIMEOUT_MS = 25000;

// The calls: RadioReference's name, its number arguments, and values always sent
const CALLS = {
	signin: { op: "getUserData", args: [] },
	zip: { op: "getZipcodeInfo", args: ["zipcode"] },
	countries: { op: "getCountryList", args: [], open: true },
	country: { op: "getCountryInfo", args: ["coid"] },
	state: { op: "getStateInfo", args: ["stid"] },
	county: { op: "getCountyInfo", args: ["ctid"] },
	agency: { op: "getAgencyInfo", args: ["aid"] },
	frequencies: { op: "getSubcatFreqs", args: ["scid"] },
	modes: { op: "getMode", args: [], fixed: ["mode"] },
	system: { op: "getTrsDetails", args: ["sid"] },
	sites: { op: "getTrsSites", args: ["sid"] },
	categories: { op: "getTrsTalkgroupCats", args: ["sid"] },
	talkgroups: { op: "getTrsTalkgroups", args: ["sid"], fixed: ["tgCid", "tgTag", "tgDec"] },	// 0: all
	types: { op: "getTrsType", args: [], fixed: ["id"] },
	flavors: { op: "getTrsFlavor", args: [], fixed: ["id"] },
	voices: { op: "getTrsVoice", args: [], fixed: ["id"] },
};

// The editor's addresses. A page opened from disk (the desktop app, the offline copy) sends "null", a copy served on
// the user's own computer localhost
const SITES = new Set(["https://www.flashmydm32.com", "https://flashmydm32.com", "null"]);
export const allowed = (origin) => origin != null && (SITES.has(origin) || /^http:\/\/(localhost|127\.0\.0\.1)(:\d{1,5})?$/.test(origin));

const xml = (s) => String(s).replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);

export function envelope(call, args, { user, pass, key }) {
	const c = CALLS[call];
	const int = (n, v) => `<${n} xsi:type="xsd:int">${v}</${n}>`;
	const str = (n, v) => `<${n} xsi:type="xsd:string">${xml(v)}</${n}>`;
	return `<?xml version="1.0" encoding="UTF-8"?><SOAP-ENV:Envelope xmlns:SOAP-ENV="http://schemas.xmlsoap.org/soap/envelope/"` +
		` xmlns:xsd="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xmlns:tns="${NS}"` +
		` SOAP-ENV:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><SOAP-ENV:Body><tns:${c.op}>` +
		c.args.map((n, i) => int(n, args[i])).join("") + (c.fixed ?? []).map((n) => int(n, 0)).join("") +
		(c.open ? "" : `<authInfo xsi:type="tns:authInfo">${str("username", user)}${str("password", pass)}${str("appKey", key)}` +
			`${str("version", API_VERSION)}${str("style", "rpc")}</authInfo>`) +
		`</tns:${c.op}></SOAP-ENV:Body></SOAP-ENV:Envelope>`;
}

// A fault's text, sorted into the few reasons the editor explains. Its words stay here: they could repeat what was sent
export function faultCode(text) {
	const s = (/<faultstring[^>]*>([\s\S]*?)<\/faultstring>/i.exec(text)?.[1] ?? "").toLowerCase();
	if (/app\s*key|api\s*key|application key/.test(s)) return "app_key";
	if (/premium|subscri|expired/.test(s)) return "premium";
	if (/password|user\s*name|log\s*in|login|auth|credential/.test(s)) return "sign_in";
	return "upstream";
}

// --- The token: when it ends, and an HMAC of that and the sign-in, keyed from the application key ---

const enc = new TextEncoder();
async function mac(secret, text) {
	const k = await crypto.subtle.importKey("raw", enc.encode(`rr-relay token ${secret}`), { name: "HMAC", hash: "SHA-256" }, false, ["sign"]);
	return [...new Uint8Array(await crypto.subtle.sign("HMAC", k, enc.encode(text)))].map((b) => b.toString(16).padStart(2, "0")).join("");
}
const signed = (end, user, pass) => JSON.stringify([end, user, pass]);
export async function makeToken(secret, user, pass, now = Date.now()) {
	const end = now + TOKEN_MS;
	return `${end}.${await mac(secret, signed(end, user, pass))}`;
}
export async function goodToken(secret, token, user, pass, now = Date.now()) {
	const m = /^(\d{13})\.([0-9a-f]{64})$/.exec(String(token ?? ""));
	if (!m || Number(m[1]) < now) return false;
	const want = await mac(secret, signed(Number(m[1]), user, pass));
	let diff = 0;
	for (let i = 0; i < want.length; i++) diff |= want.charCodeAt(i) ^ m[2].charCodeAt(i);
	return diff === 0;
}

// --- The request ---

function parse(text) {
	let b;
	try {
		b = JSON.parse(text);
	} catch {
		return null;
	}
	const c = b && typeof b === "object" && Object.hasOwn(CALLS, b.call) ? CALLS[b.call] : null;
	if (!c) return null;
	const args = b.args ?? [];
	if (!Array.isArray(args) || args.length !== c.args.length || args.some((n) => !Number.isInteger(n) || n < 0 || n > 0x7FFFFFFF)) return null;
	const word = (s, max) => typeof s === "string" && s.length >= 1 && s.length <= max && !/[\u0000-\u001F]/.test(s);
	if (!word(b.user, 100) || !word(b.pass, 200)) return null;
	return { call: b.call, args, user: b.user, pass: b.pass, token: b.token };
}

const within = async (limiter, key) => !limiter || (await limiter.limit({ key })).success;

export default {
	async fetch(request, env) {
		const origin = request.headers.get("Origin");
		const cors = allowed(origin) ? { "Access-Control-Allow-Origin": origin, "Access-Control-Expose-Headers": "X-RR-Token", Vary: "Origin" } : { Vary: "Origin" };
		const head = { ...cors, "Cache-Control": "no-store", "X-Content-Type-Options": "nosniff" };
		const fail = (status, error) => new Response(JSON.stringify({ error }), { status, headers: { ...head, "Content-Type": "application/json" } });
		if (!allowed(origin)) return fail(403, "not_allowed");
		if (request.method === "OPTIONS") {
			return new Response(null, { status: 204, headers: { ...head, "Access-Control-Allow-Methods": "POST", "Access-Control-Allow-Headers": "Content-Type", "Access-Control-Max-Age": "86400" } });
		}
		if (request.method !== "POST") return fail(405, "bad_request");
		if (!env.RR_APP_KEY) return fail(503, "not_ready");
		const ip = request.headers.get("CF-Connecting-IP") ?? "";
		if (!(await within(env.CALLS, ip))) return fail(429, "too_many");
		if (Number(request.headers.get("Content-Length") ?? 0) > BODY_MAX) return fail(413, "bad_request");
		const text = await request.text();
		const r = text.length > BODY_MAX ? null : parse(text);
		if (!r) return fail(400, "bad_request");
		if (r.call === "signin") {
			if (!(await within(env.SIGNINS, ip)) || !(await within(env.SIGNINS, `user ${r.user.toLowerCase()}`))) return fail(429, "too_many");
		} else if (!(await goodToken(env.RR_APP_KEY, r.token, r.user, r.pass))) {
			return fail(401, "expired");
		}

		let answer, status;
		try {
			const res = await fetch(API, {
				method: "POST", redirect: "manual", signal: AbortSignal.timeout(TIMEOUT_MS),
				headers: { "Content-Type": "text/xml; charset=utf-8", SOAPAction: `"${NS}#${CALLS[r.call].op}"` },
				body: envelope(r.call, r.args, { user: r.user, pass: r.pass, key: env.RR_APP_KEY }),
			});
			status = res.status;
			if (Number(res.headers.get("Content-Length") ?? 0) > ANSWER_MAX) return fail(502, "upstream");
			answer = await res.text();
		} catch {
			return fail(504, "no_answer");	// the error's own text may hold the request
		}
		if (status !== 200 || /<(?:[\w-]+:)?Fault[\s>]/.test(answer.slice(0, 4096))) {
			const code = faultCode(answer);
			return fail({ sign_in: 401, premium: 403 }[code] ?? 502, code);
		}
		// Never seen to happen, never passed on
		if (answer.length > ANSWER_MAX || answer.includes(env.RR_APP_KEY) || !answer.includes(`${CALLS[r.call].op}Response`)) return fail(502, "upstream");
		const extra = r.call === "signin" ? { "X-RR-Token": await makeToken(env.RR_APP_KEY, r.user, r.pass) } : {};
		return new Response(answer, { headers: { ...head, ...extra, "Content-Type": "text/xml; charset=utf-8" } });
	},
};
