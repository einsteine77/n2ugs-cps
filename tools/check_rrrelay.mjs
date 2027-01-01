// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The RadioReference relay (server/rr-relay/worker.js) against a pretend RadioReference: what it sends, whom it refuses,
// and that no answer ever holds the key or the password. Made-up sign-in and key. Run from the repository root:
//
//     node tools/check_rrrelay.mjs
import relay, { allowed, envelope, faultCode, goodToken, makeToken } from "../server/rr-relay/worker.js";

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${got}`));
	if (!ok) failed++;
};
const KEY = "made-up-key-123", USER = "sample&user", PASS = "p<a>s's\"&";
const limiter = (max) => {
	const n = new Map();
	return { async limit({ key }) { n.set(key, (n.get(key) ?? 0) + 1); return { success: n.get(key) <= max }; } };
};
const env = (more = {}) => ({ RR_APP_KEY: KEY, CALLS: limiter(60), SIGNINS: limiter(6), ...more });
let sent = [], answer = null;
globalThis.fetch = async (url, o) => {
	sent.push({ url: String(url), ...o });
	return answer(o.body);
};
const ok = (body) => new Response(`<Envelope><Body><ns1:${/<tns:(\w+)>/.exec(body)[1]}Response><return/></ns1:x></Body></Envelope>`);
const fault = (text, status = 500) => () => new Response(`<SOAP-ENV:Envelope><SOAP-ENV:Body><SOAP-ENV:Fault><faultcode>x</faultcode><faultstring>${text}</faultstring></SOAP-ENV:Fault></SOAP-ENV:Body></SOAP-ENV:Envelope>`, { status });
const seen = [];
async function ask(body, { e = env(), origin = "https://www.flashmydm32.com", method = "POST", ip = "192.0.2.1", raw = null } = {}) {
	const headers = { "CF-Connecting-IP": ip, ...(origin == null ? {} : { Origin: origin }) };
	const r = await relay.fetch(new Request("https://relay.test/", { method, headers, ...(method === "POST" ? { body: raw ?? JSON.stringify(body) } : {}) }), e);
	const text = await r.text();
	seen.push(text + [...r.headers].join());
	let error = null;
	try { error = JSON.parse(text).error; } catch { /* XML */ }
	return { status: r.status, text, error, headers: r.headers };
}
const auth = { user: USER, pass: PASS };

answer = ok;
const e = env();
const s = await ask({ call: "signin", args: [], ...auth }, { e });
const token = s.headers.get("X-RR-Token");
check("sign-in answered, with a token", s.status === 200 && !!token && s.headers.get("Access-Control-Expose-Headers") === "X-RR-Token", s.text);
check("sent to RadioReference's API", sent[0].url === "https://api.radioreference.com/soap2/index.php" && sent[0].redirect === "manual");
check("the sign-in and key are in it, escaped", sent[0].body.includes("<username xsi:type=\"xsd:string\">sample&#38;user<") && sent[0].body.includes("p&#60;a&#62;s&#39;s&#34;&#38;") && sent[0].body.includes(KEY));
const sys = await ask({ call: "talkgroups", args: [7804], ...auth, token }, { e });
check("a call with the token", sys.status === 200 && sent[1].body.includes("<sid xsi:type=\"xsd:int\">7804</sid><tgCid xsi:type=\"xsd:int\">0</tgCid>"));
check("the country list carries no sign-in", !envelope("countries", [], { user: "u", pass: "p", key: "k" }).includes("authInfo"));
check("never cached", sys.headers.get("Cache-Control") === "no-store");

sent = [];
const refused = async (name, body, status, error, o) => {
	const r = await ask(body, { e: env(), ...o });
	check(name, r.status === status && r.error === error && !sent.length, `${r.status} ${r.error} sent ${sent.length}`);
	sent = [];
};
const good = { call: "sites", args: [1], ...auth, token };
await refused("no token", { ...good, token: undefined }, 401, "expired");
await refused("another password's token", { ...good, pass: "other" }, 401, "expired");
await refused("a changed token", { ...good, token: token.slice(0, -1) + (token.endsWith("0") ? "1" : "0") }, 401, "expired");
await refused("another website", good, 403, "not_allowed", { origin: "https://example.com" });
await refused("a lookalike", good, 403, "not_allowed", { origin: "https://www.flashmydm32.com.example.com" });
await refused("no origin", good, 403, "not_allowed", { origin: null });
await refused("a call it doesn't know", { ...good, call: "getUserFeedBroadcasts" }, 400, "bad_request");
await refused("an object's own word as a call", { ...good, call: "constructor" }, 400, "bad_request");
await refused("text for a number", { ...good, args: ["1</sid>"] }, 400, "bad_request");
await refused("too many arguments", { ...good, args: [1, 2] }, 400, "bad_request");
await refused("no password", { ...good, pass: "" }, 400, "bad_request");
await refused("not JSON", null, 400, "bad_request", { raw: "<xml/>" });
await refused("a huge request", null, 400, "bad_request", { raw: JSON.stringify({ ...good, pad: "x".repeat(5000) }) });
await refused("GET", null, 405, "bad_request", { method: "GET" });
await refused("no key set yet", good, 503, "not_ready", { e: env({ RR_APP_KEY: "" }) });
check("the offline copy and localhost", allowed("null") && allowed("http://localhost:8338") && allowed("http://127.0.0.1:8791") && !allowed("http://localhost.example.com") && !allowed("https://evil.test"));
const pre = await ask(null, { method: "OPTIONS" });
check("the browser's preflight", pre.status === 204 && pre.headers.get("Access-Control-Allow-Headers") === "Content-Type");

const t0 = 1.8e12, tk = await makeToken(KEY, USER, PASS, t0);
check("a token lasts two hours", await goodToken(KEY, tk, USER, PASS, t0 + 7.1e6) && !(await goodToken(KEY, tk, USER, PASS, t0 + 7.3e6)));
check("a new key ends the tokens", !(await goodToken("other", tk, USER, PASS, t0)));

// Limits: wrong passwords from one address, and against one user from many
answer = fault("Invalid username or password");
const e2 = env();
const tries = [];
for (let i = 0; i < 8; i++) tries.push((await ask({ call: "signin", args: [], user: `u${i}`, pass: "x" }, { e: e2 })).error);
check("sign-ins from one address stop at 6", tries.join() === "sign_in,sign_in,sign_in,sign_in,sign_in,sign_in,too_many,too_many", tries);
const e3 = env(), tries2 = [];
for (let i = 0; i < 7; i++) tries2.push((await ask({ call: "signin", args: [], user: i % 2 ? "Same" : "same", pass: `x${i}` }, { e: e3, ip: `192.0.2.${i}` })).error);
check("and for one username from many addresses", tries2[5] === "sign_in" && tries2[6] === "too_many", tries2);

// Faults: a reason, never RadioReference's words
check("faults sorted", [["Invalid appKey", "app_key"], ["Premium subscription required", "premium"], ["Login failed", "sign_in"], ["Database down", "upstream"]].every(([x, c]) => faultCode(`<faultstring>${x}</faultstring>`) === c));
answer = fault(`Bad password ${PASS} key ${KEY}`);
check("a fault that repeats them", (await ask({ call: "signin", args: [], ...auth })).error === "sign_in");
answer = fault("Login failed", 200);
check("a fault with status 200, and no token", (await ask({ call: "signin", args: [], ...auth })).headers.get("X-RR-Token") === null);
answer = () => new Response(`<getUserDataResponse>${KEY}</getUserDataResponse>`);
check("an answer holding the key is dropped", (await ask({ call: "signin", args: [], ...auth })).error === "upstream");
answer = () => new Response("<html>maintenance</html>");
check("a page instead of an answer", (await ask({ call: "signin", args: [], ...auth })).error === "upstream");
answer = () => { throw new Error(`request failed: ${PASS} ${KEY}`); };
check("no answer", (await ask({ call: "signin", args: [], ...auth })).error === "no_answer");
answer = () => new Response(null, { status: 302, headers: { Location: "https://example.com/" } });
check("a redirect isn't followed", (await ask({ call: "signin", args: [], ...auth })).error === "upstream");
check("no answer ever held the key or the password", seen.length > 30 && !seen.some((x) => x.includes(KEY) || x.includes(PASS)));

console.log(failed ? `${failed} failed` : "all passed");
process.exit(failed ? 1 : 0);
