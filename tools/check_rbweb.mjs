// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// Authorize with RepeaterBook in the web editor (server/rb-connect): the sign-in, the token and the lookups against
// RepeaterBook's browser guide, with made-up answers and a clock of our own; nothing here reaches RepeaterBook.
//
//     node tools/check_rbweb.mjs          the checks
//     node tools/check_rbweb.mjs serve    the editor on http://localhost:8801 with a made-up RepeaterBook, to try by hand
import fs from "node:fs";
import http from "node:http";
import path from "node:path";
import { createHash } from "node:crypto";
import { begin, callsignOk, challenge, createClient, finish, newAttempt } from "../server/rb-connect/public/connect.js";
import * as live from "../server/rb-connect/public/config.js";
import { CONNECT, webBridge } from "../static/js/editor/rbweb.js";
import { empty } from "../static/js/codeplug/model.js";
import { importRepeaters, listingUrl, webRow } from "../static/js/codeplug/repeaterbook.js";
import { PROVINCES } from "../static/js/editor/rbimport.js";

const ROOT = path.resolve(import.meta.dirname, ".."), PAGES = path.join(ROOT, "server/rb-connect/public");
if (process.argv[2] === "serve") serve();
else await checks();

async function checks() {
	let failed = 0;
	const check = (name, ok, got = "") => {
		console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${JSON.stringify(got)}`));
		if (!ok) failed++;
	};
	const config = { CLIENT_ID: "test-client", BASE: "https://www.repeaterbook.com" }, redirect = "https://rb.flashmydm32.com/callback";
	const memory = () => {
		const m = new Map();
		return { getItem: (k) => m.get(k) ?? null, setItem: (k, v) => m.set(k, String(v)), removeItem: (k) => m.delete(k), all: () => JSON.stringify([...m]) };
	};
	const seen = [];
	let answer = () => [200, {}];
	const send = async (url, init) => {
		seen.push({ url, ...init });
		const [status, body, headers = {}] = answer();
		return new Response(typeof body === "string" ? body : JSON.stringify(body), { status, headers });
	};
	const strict = (x) => x.method === "POST" && x.credentials === "omit" && x.redirect === "error" && x.cache === "no-store";

	// --- Off until approved: both switches ---
	const WWW = "https://www.flashmydm32.com", framer = /frame-ancestors (https:\S+)/.exec(fs.readFileSync(path.join(PAGES, "_headers"), "utf8"))[1];
	check("the registered client ID", live.CLIENT_ID === "rbapp-206-browser" && live.BASE === config.BASE, live.CLIENT_ID);
	check("one site alone may use the bridge", live.EDITOR === framer, [live.EDITOR, framer]);
	check("off on the public site until the release: both switches agree", CONNECT ? live.EDITOR === WWW : live.EDITOR !== WWW, [CONNECT, live.EDITOR]);
	check("no button away from the site", webBridge() === null);

	// --- The sign-in ---
	check("PKCE S256 (RFC 7636, appendix B)", await challenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk") === "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
	const session = memory(), attempt = newAttempt();
	const start = async () => new URL(await begin({ config, redirect, attempt, session }));
	let u = await start(), q = u.searchParams;
	const kept = JSON.parse(session.getItem("rb-attempt"));
	check("the authorize address", u.origin + u.pathname === "https://www.repeaterbook.com/oauth/authorize.php" && q.get("response_type") === "code" && q.get("client_id") === "test-client" &&
		q.get("redirect_uri") === redirect && q.get("scope") === "programming.import" && q.get("code_challenge_method") === "S256" && [...q].length === 7, u.href);
	check("state and verifier: 32 random bytes each, not the same, new each time", /^[\w-]{43}$/.test(kept.state) && /^[\w-]{43}$/.test(kept.verifier) && kept.state !== kept.verifier && (await start()).searchParams.get("state") !== kept.state);
	check("the challenge is the verifier's, which isn't sent", q.get("code_challenge") === createHash("sha256").update(kept.verifier).digest("base64url") && !u.href.includes(kept.verifier));

	const TOKEN = "TEST-ONLY-access-token";
	const back = async (query, reply = [200, { access_token: TOKEN, token_type: "Bearer", expires_in: 900 }]) => {
		const state = (await start()).searchParams.get("state");
		answer = () => reply;
		return finish({ config, redirect, query: query(state), session, send });
	};
	const good = (state) => `?code=abc&state=${state}`;
	let r = await back(good);
	const body = new URLSearchParams(seen[0].body);
	check("the token request", seen.length === 1 && seen[0].url === "https://www.repeaterbook.com/oauth/token.php" && strict(seen[0]) && !seen[0].headers && body.get("grant_type") === "authorization_code" &&
		body.get("client_id") === "test-client" && body.get("code") === "abc" && body.get("redirect_uri") === redirect && body.get("code_verifier").length === 43 && [...body].length === 5, seen[0]);
	check("a token, 15 minutes", r.token === TOKEN && r.ms === 900e3 && r.attempt === attempt, r);
	check("state and verifier are used up", session.getItem("rb-attempt") === null && (await finish({ config, redirect, query: "?code=abc&state=x", session, send })).error === "state" && seen.length === 1);
	for (const [name, query, want] of [["another state", () => "?code=abc&state=x", "state"], ["no state", () => "?code=abc", "state"], ["two states", (s) => `?code=abc&state=${s}&state=${s}`, "state"],
		["cancelled", (s) => `?error=access_denied&state=${s}`, "denied"], ["an error", (s) => `?error=server_error&state=${s}`, "server"], ["an error beside a code", (s) => `?code=abc&error=x&state=${s}`, "server"], ["no code", (s) => `?state=${s}`, "server"]]) {
		r = await back(query);
		check(`${name}: ${want}, nothing sent, nothing kept`, r.error === want && !r.token && seen.length === 1 && session.getItem("rb-attempt") === null, r);
	}
	check("a longer life is cut to 15 minutes, a shorter one kept", (await back(good, [200, { access_token: TOKEN, expires_in: 86400 }])).ms === 900e3 && (await back(good, [200, { access_token: TOKEN, expires_in: 60 }])).ms === 60e3);
	for (const [name, reply, want] of [["400", [400, { error: "invalid_grant" }], "server"], ["403", [403, ""], "app"], ["no JSON", [200, "<html>"], "server"], ["no token", [200, {}], "server"], ["another kind of token", [200, { access_token: TOKEN, token_type: "mac" }], "server"]])
		check(`token refused, ${name}: ${want}`, (r = await back(good, reply)).error === want && !r.token, r);

	// --- The lookup ---
	let clock = Date.parse("2026-12-30T12:00:00Z");
	const store = memory();
	const client = (more = {}) => createClient({ config, store, send, now: () => clock, ...more });
	const step = (ms = 10e3) => (clock += ms);
	const sign = (c) => c.take({ attempt: c.status().attempt, token: TOKEN, ms: 900e3 });
	const row = (more = {}) => ({ callsign: "W0TST", city: "Sampletown", receive_mhz: "146.940", transmit_mhz: "146.340", tx_tone: "107.2", rx_tone: "", url: "https://www.repeaterbook.com/repeaters/details.php?state_id=36&ID=1", ...more });
	let rb = client();
	seen.length = 0;
	answer = () => [200, { results: [row()] }];
	check("no token: nothing sent", (await rb.search("36", "W0TST")).error === "token" && !seen.length);
	check("another window's token isn't taken", rb.take({ attempt: newAttempt(), token: TOKEN, ms: 900e3 }) === false && !rb.status().token);
	const old = rb.status().attempt;
	check("its own is, once", sign(rb) && rb.status().token && rb.take({ attempt: old, token: "OTHER-token", ms: 1 }) === false && !JSON.stringify(rb.status()).includes(TOKEN), rb.status());
	for (const [s, c] of [["36", "W0"], ["36", "w0tst"], ["36", "W0%"], ["36", "W0TST*"], ["36", "W0TSTW0TSTW"], ["", "W0TST"], ["6", "W0TST"], [36, "W0TST"], ["36", ["W0TST"]], [undefined, undefined]])
		if ((await rb.search(s, c)).error !== "call") check(`refused: ${s} ${c}`, false);
	check("wildcards, parts and odd states: nothing sent", !seen.length && callsignOk("W0TST") && callsignOk("ABC1234567"));
	r = await rb.search("06", "W0TST");
	check("one lookup, as the guide has it", seen.length === 1 && seen[0].url === "https://www.repeaterbook.com/api/programming.php?client_id=test-client" && strict(seen[0]) && seen[0].body === '{"state_id":"06","callsign":"W0TST"}' &&
		seen[0].headers.Authorization === `Bearer ${TOKEN}` && seen[0].headers["Content-Type"] === "application/json", seen[0]);
	check("a listing", r.rows?.length === 1 && r.left === 59 && !JSON.stringify(r).includes(TOKEN), r);
	check("within 10 seconds: nothing sent, after loading the page again too", (await rb.search("36", "W0TST")).error === "wait" && (sign(rb = client()), await rb.search("36", "W0TST")).error === "wait" && seen.length === 1);
	step();
	const two = await Promise.all([rb.search("36", "W0TST"), rb.search("36", "W0TST")]);
	check("one at a time", two[1].error === "busy" && !two[0].error && seen.length === 2, two);
	step();
	check("nor beside another tab's", (sign(rb = client({ lock: async () => null })), await rb.search("36", "W0TST")).error === "busy" && seen.length === 2);
	check("neither token nor result is stored", !/TEST-ONLY|W0TST/.test(store.all()) && !session.all().includes("TEST-ONLY"), store.all());
	sign(rb = client());
	const once = async (name, reply, want, token) => {
		step(3 * 3600e3);
		sign(rb);
		const n = seen.length;
		answer = () => reply;
		const x = await rb.search("36", "W0TST");
		check(`${name}: ${want}, not sent again, ${token ? "still connected" : "token cleared"}`, x.error === want && seen.length === n + 1 && x.token === token && !x.rows, x);
		return x;
	};
	await once("401", [401, {}], "token", false);
	await once("403", [403, {}], "app", false);
	await once("400", [400, {}], "call", true);
	await once("422", [422, {}], "call", true);
	await once("500", [500, "oops"], "server", true);
	await once("no JSON", [200, "<html>"], "server", true);
	await once("an answer we can't read isn't 'nothing found'", [200, { status: "ok" }], "server", true);
	r = await once("429 for 90 s", [429, "", { "Retry-After": "90" }], "limited", true);
	check("until then", r.until === clock + 90e3, r);
	step(89e3);
	const n = seen.length;
	sign(rb = client());
	check("Retry-After holds, after loading the page again too", (await rb.search("36", "W0TST")).error === "limited" && seen.length === n);
	r = await once("429 with no time", [429, ""], "limited", true);
	check("a minute", r.until === clock + 60e3, r);
	step(60e3);
	answer = () => [200, { results: [] }];
	r = await rb.search("36", "W0TST");
	check("nothing found", r.rows?.length === 0 && !r.error, r);
	step();
	answer = () => [200, { attribution: "Data courtesy of RepeaterBook.com", results: [row({ notes: "x" }), row({ callsign: "W0TSTX" }), null, ...Array.from({ length: 20 }, () => row())] }];
	r = await rb.search("36", "W0TST");
	check("that callsign alone, 10 at most, only what a channel needs", r.rows?.length === 10 && !("notes" in r.rows[0]) && r.credit === "Data courtesy of RepeaterBook.com", r);
	sign(rb);
	step(900e3);
	const sent = seen.length;
	check("after 15 minutes: asked to authorize again", !rb.status().token && (await rb.search("36", "W0TST")).error === "token" && seen.length === sent);
	const late = rb.status().attempt;
	sign(rb);
	rb.forget();
	check("disconnected: no token, and an open sign-in no longer counts", !rb.status().token && !rb.take({ attempt: late, token: TOKEN, ms: 900e3 }));
	rb = client({ send: () => Promise.reject(new Error(`secret ${TOKEN}`)) });
	sign(rb);
	r = await rb.search("36", "W0TST");
	check("offline, with no detail", r.error === "offline" && !JSON.stringify(r).includes("secret"), r);
	clock = Date.parse("2027-01-02T00:00:05Z");
	answer = () => [200, { results: [] }];
	rb = client();
	let count = 0;
	for (let i = 0; i < 65; i++, step()) sign(rb), (await rb.search("36", "W0TST")).error || count++;
	sign(rb = client());
	r = await rb.search("36", "W0TST");
	check("60 a UTC day, after loading the page again too", count === 60 && r.error === "day" && r.until === Date.parse("2027-01-03T00:00:00Z"), [count, r]);

	// A sign-in told to wait: the token address shows the wait in its answer alone
	clock = Date.parse("2027-01-05T12:00:00Z");
	rb = client();
	r = await back(good, [429, { error: "rate_limited", retry_after: 60 }]);
	check("token refused, 429: limited, with the wait", r.error === "limited" && r.retry === 60 && !r.token, r);
	seen.length = 0;
	rb.take({ ...r, attempt: rb.status().attempt });
	check("no sign-in and no lookup until then, after loading the page again too", rb.status().blocked === clock + 60e3 && rb.status().until === clock + 60e3 && (sign(rb = client()), await rb.search("41", "W1ABC")).error === "limited" && !seen.length, rb.status());
	step(60e3);
	check("then free again", rb.status().blocked === 0 && rb.status().until === 0, rb.status());
	answer = () => [429, { error: "rate_limited", retry_after: 45 }];
	r = await rb.search("41", "W1ABC");
	check("a lookup's retry_after counts when there is no header", r.error === "limited" && r.until === clock + 45e3, r);
	step(45e3);
	sign(rb);
	answer = () => [401, { error: "invalid_token" }];
	r = await rb.search("41", "W1ABC");
	const again = rb.status().attempt;
	check("a session RepeaterBook ended early: authorize again, and that works", r.error === "token" && !r.token && !r.ends && rb.take({ attempt: again, token: TOKEN, ms: 900e3 }) && rb.status().token, r);
	rb = client();
	r = await back((s) => `?error=access_denied&state=${s}`);
	rb.take({ ...r, attempt: rb.status().attempt });
	check("cancelled: not connected, not held up, and the next try works", !rb.status().token && !rb.status().blocked && sign(rb) && rb.status().token);

	// RepeaterBook's own example answers (a made-up listing)
	const SAMPLE = '{"attribution":"Data courtesy of RepeaterBook.com","url":"https://www.repeaterbook.com/","results":[{"callsign":"W1ABC","city":"Example","receive_mhz":"145.110000","transmit_mhz":"144.510000","tx_tone":"D023","rx_tone":"100.0","url":"https://www.repeaterbook.com/repeaters/details.php?state_id=41&ID=0"}]}';
	step();
	answer = () => [200, SAMPLE];
	r = await rb.search("41", "W1ABC");
	const sample = empty();
	importRepeaters(sample, r.rows.map((x) => ({ row: webRow(x, "41"), mode: "FM" })), { tx: true });
	const [w] = sample.channels;
	check("RepeaterBook's example, as a channel", r.rows.length === 1 && r.credit === "Data courtesy of RepeaterBook.com" && w.rxHz === 145110000 && w.txHz === 144510000 && w.txTone === "D023N" && w.rxTone === "100.0" && !w.rxOnly && w.name === "W1ABC Example", w);
	check("its page", listingUrl(webRow(r.rows[0], "41")) === "https://www.repeaterbook.com/repeaters/details.php?state_id=41&ID=0");
	step();
	answer = () => [200, '{"attribution":"Data courtesy of RepeaterBook.com","url":"https://www.repeaterbook.com/","results":[]}'];
	check("RepeaterBook's example of no matches", (r = await rb.search("41", "W1ABC")).rows?.length === 0 && !r.error, r);
	check("the 13 provinces and territories", PROVINCES.length === 13 && PROVINCES.map(([id]) => id).sort().join() === "CA01,CA02,CA03,CA04,CA05,CA07,CA08,CA09,CA10,CA11,CA12,CA13,CA14");
	step();
	seen.length = 0;
	r = await rb.search("CA08", "VE3TST");
	check("a province is sent as text", !r.error && seen[0].body === '{"state_id":"CA08","callsign":"VE3TST"}', r);

	// --- As channels ---
	const m = empty();
	const plain = webRow(row(), "36"), uhf = webRow(row({ receive_mhz: 444.5, transmit_mhz: 449.5, tx_tone: null, rx_tone: "D023" }), "36"), odd = webRow(row({ receive_mhz: "145.110", transmit_mhz: "144.510", tx_tone: "odd" }), "36");
	r = importRepeaters(m, [plain, uhf, odd].map((x) => ({ row: x, mode: "FM" })), { zone: "Test", tx: true });
	const [a, b, c] = m.channels;
	check("FM, both ways, with its tones", a.rxHz === 146940000 && a.txHz === 146340000 && a.txTone === "107.2" && a.rxTone === "" && a.mode === "fm" && !a.rxOnly, a);
	check("no tone up, a DCS down", b.rxHz === 444500000 && b.txHz === 449500000 && b.txTone === "" && b.rxTone === "D023N", b);
	check("a tone we can't read is left out, and said", c.txTone === "" && r.notes.some((x) => x.code === "tone"), r);
	for (const [name, more, want] of [["both tones", { rx_tone: "107.2" }, false], ["no receive tone", { rx_tone: "" }, true], ["a null transmit tone", { tx_tone: null, rx_tone: "100.0" }, true]]) {
		const x = empty(), y = importRepeaters(x, [{ row: webRow(row(more), "36"), mode: "FM" }], {}), ch = x.channels[0];
		check(`${name}: ${want ? "left unset and said, the other not copied" : "nothing to say"}`, y.notes.some((z) => z.code === "unset") === want && ch.rxTone === (more.rx_tone ?? "") && ch.txTone === ("tx_tone" in more ? "" : "107.2"), [y, ch]);
	}
	check("one zone", m.zones.length === 1 && m.zones[0].channels.length === 3);
	check("the listing's own page, at RepeaterBook alone", listingUrl(plain).endsWith("ID=1") && listingUrl({ url: "javascript:alert(1)" }) === "https://www.repeaterbook.com/" && listingUrl({ url: "https://www.repeaterbook.com.example/x" }) === "https://www.repeaterbook.com/");
	check("other bands are left out", webRow(row({ receive_mhz: "224.5" }), "36") === null && webRow(row({ receive_mhz: "x" }), "36") === null);

	// --- The pages ---
	const headers = fs.readFileSync(path.join(PAGES, "_headers"), "utf8");
	check("scripts of our own, and RepeaterBook alone to talk to", headers.includes("default-src 'none'; script-src 'self'") && headers.includes("connect-src https://www.repeaterbook.com;") && headers.includes("Referrer-Policy: no-referrer"));
	check("no-transform: Cloudflare adds no analytics script", /Cache-Control: .*no-store.*no-transform/.test(headers));
	for (const f of ["start", "callback", "bridge"]) {
		const html = fs.readFileSync(path.join(PAGES, `${f}.html`), "utf8"), src = [...html.matchAll(/<script([^>]*)>([^<]*)/g)];
		check(`/${f}: one script, its own`, src.length === 1 && src[0][1].includes(`src="${f}.js"`) && !src[0][2], src.map((x) => x[0]));
	}
	const js = fs.readFileSync(path.join(PAGES, "callback.js"), "utf8").split("\n").filter((l) => l && !l.startsWith("//"));
	check("the callback clears its address first", js[0].includes("location.search") && js[1].includes("history.replaceState"), js.slice(0, 2));
	process.exit(failed ? 1 : 0);
}

// The editor (8801), the connection pages (8802) and a made-up RepeaterBook (8803), switched on in what is sent alone
function serve() {
	const on = (s) => s.replace(/CONNECT = "[^"]*"/, 'CONNECT = "http://localhost:8802"').replace(/CLIENT_ID = "[^"]*"/, 'CLIENT_ID = "test-client"').replace(/HOME = "[^"]*"/, 'HOME = "http://localhost:8801"')
		.replace(/EDITOR = "[^"]*"/, 'EDITOR = "http://localhost:8801"').replace('BASE = "https://www.repeaterbook.com"', 'BASE = "http://localhost:8803"');
	const types = { ".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8", ".css": "text/css", ".json": "application/json", ".svg": "image/svg+xml", ".woff2": "font/woff2", ".png": "image/png", ".webp": "image/webp" };
	const files = (port, root, headers = () => ({})) => http.createServer((q, s) => {
		let f = path.join(root, decodeURIComponent(q.url.split(/[?#]/)[0]));
		if (!f.startsWith(root) || /sw\.js$/.test(f)) return s.writeHead(404).end();
		if (f.endsWith(path.sep)) f = path.join(f, "index.html");
		else if (!path.extname(f)) f += ".html";
		if (!fs.existsSync(f)) return s.writeHead(404).end();
		const b = fs.readFileSync(f);
		s.writeHead(200, { "Content-Type": types[path.extname(f)] ?? "application/octet-stream", "Cache-Control": "no-store", ...headers(q.url) });
		s.end(/\.js$/.test(f) ? on(b.toString("utf8")) : b);
	}).listen(port, "localhost");
	files(8801, process.argv[3] ? path.resolve(process.argv[3]) : ROOT);
	files(8802, PAGES, (url) => ({ "Referrer-Policy": "no-referrer", "Content-Security-Policy": `default-src 'none'; script-src 'self'; style-src 'self'; connect-src http://localhost:8803; base-uri 'none'; form-action 'none'; frame-ancestors ${url.startsWith("/bridge") ? "http://localhost:8801" : "'none'"}` }));
	const codes = new Map();
	http.createServer(async (q, s) => {
		const u = new URL(q.url, "http://localhost:8803"), p = u.searchParams;
		let body = "";
		for await (const x of q) body += x;
		const cors = { "Access-Control-Allow-Origin": "http://localhost:8802", "Access-Control-Allow-Headers": "authorization, content-type", "Access-Control-Expose-Headers": "Retry-After", "Content-Type": "application/json" };
		const say = (status, x, more = {}) => s.writeHead(status, { ...cors, ...more }).end(JSON.stringify(x));
		if (q.method === "OPTIONS") return s.writeHead(204, cors).end();
		if (u.pathname === "/oauth/authorize.php") {
			const code = `c${codes.size}`, to = (x) => `${p.get("redirect_uri")}?${new URLSearchParams({ ...x, state: p.get("state") })}`;
			codes.set(code, p.get("code_challenge")).set(`short-${code}`, p.get("code_challenge"));
			// as strict as a real one may be: the opener is cut off
			return s.writeHead(200, { "Content-Type": "text/html", "Cross-Origin-Opener-Policy": "same-origin" })
				.end(`<h1>Made-up RepeaterBook</h1><p><a id="yes" href="${to({ code })}">Approve</a> <a id="short" href="${to({ code: `short-${code}` })}">Approve for 5 seconds</a> <a id="no" href="${to({ error: "access_denied" })}">Cancel</a>`);
		}
		if (u.pathname === "/oauth/token.php") {
			const b = new URLSearchParams(body), ok = codes.get(b.get("code")) === createHash("sha256").update(b.get("code_verifier") ?? "").digest("base64url");
			codes.delete(b.get("code"));
			return ok ? say(200, { access_token: "TEST-ONLY-access-token", token_type: "Bearer", expires_in: b.get("code").startsWith("short") ? 5 : 900 }) : say(400, { error: "invalid_grant" });
		}
		if (u.pathname === "/api/programming.php") {
			if (q.headers.authorization !== "Bearer TEST-ONLY-access-token") return say(401, {});
			const { callsign, state_id: state } = JSON.parse(body), url = `https://www.repeaterbook.com/repeaters/details.php?state_id=${state}&ID=1`;
			if (callsign === "W0LIMIT") return say(429, { error: "rate_limited", retry_after: 30 }, { "Retry-After": "30" });
			if (callsign === "W0NONE") return say(200, { attribution: "Data courtesy of RepeaterBook.com", url: "https://www.repeaterbook.com/", results: [] });
			if (callsign === "W0GONE") return say(401, { error: "invalid_token" });
			return say(200, { attribution: "Data courtesy of RepeaterBook.com", url: "https://www.repeaterbook.com/", results: [{ callsign, city: "Sampletown", receive_mhz: "146.940000", transmit_mhz: "146.340000", tx_tone: "107.2", rx_tone: "", url },
				{ callsign, city: "Exampleville", receive_mhz: "444.500000", transmit_mhz: "449.500000", tx_tone: "D023", rx_tone: "100.0", url },
				{ callsign, city: "Otherville", receive_mhz: "444.500000", transmit_mhz: "449.500000", tx_tone: "D025", rx_tone: "D023", url }] });
		}
		say(404, {});
	}).listen(8803, "localhost");
	console.log("http://localhost:8801/codeplug/");
}
