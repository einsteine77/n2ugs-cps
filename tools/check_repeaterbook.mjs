// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// RepeaterBook in the desktop app: the terms it was approved on (electron/repeaterbook.js), against a server of our own
// and a clock of our own, and listings as channels and a zone (static/js/codeplug/repeaterbook.js). Made-up listings;
// nothing here reaches RepeaterBook. Run from the repository root:
//
//     node tools/check_repeaterbook.mjs
import { createRequire } from "node:module";
import http from "node:http";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { decode, empty, encode } from "../static/js/codeplug/model.js";
import { existing, importRepeaters, listingUrl, modesOf, toneOf } from "../static/js/codeplug/repeaterbook.js";
import { countiesOf } from "../static/js/codeplug/uscounties.js";
import { STATES as MENU } from "../static/js/editor/rbimport.js";

const { createClient, transport, STATES } = createRequire(import.meta.url)("../electron/repeaterbook.js");
let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${JSON.stringify(got)}`));
	if (!ok) failed++;
};

// --- The client ---

const TOKEN = "rbuapp_TEST_ONLY_0123456789";
const row = (n, more = {}) => ({ "State ID": "36", "Rptr ID": n, Frequency: "146.94000", "Input Freq": "146.34000", PL: "107.2", TSQ: "", "Nearest City": "Sampletown",
	County: "Erie", Callsign: "W0TST", Use: "OPEN", "Operational Status": "On-air", "FM Analog": "Yes", ...more });
const seen = [];
let answer = () => [200, { count: 1, results: [row(1)] }];
const server = http.createServer((q, s) => {
	seen.push({ url: q.url, headers: q.headers });
	const [status, body, headers = {}] = answer(q);
	s.writeHead(status, headers);
	s.end(typeof body === "string" ? body : JSON.stringify(body));
});
await new Promise((r) => server.listen(0, "127.0.0.1", r));
const dir = fs.mkdtempSync(path.join(os.tmpdir(), "rbcheck-")), file = path.join(dir, "rb.json");
let clock = Date.parse("2026-12-30T12:00:00Z");
const secrets = { available: () => true, encrypt: (x) => Buffer.from(x).toString("hex"), decrypt: (x) => Buffer.from(x, "hex").toString() };
const client = (more = {}) => createClient({ version: "1.2.3", file, secrets, now: () => clock, request: transport(http, { hostname: "127.0.0.1", port: server.address().port }), ...more });
const erie = { state: "36", county: "Erie" };
const step = (ms = 10e3) => (clock += ms);

let rb = client(), r = await rb.search(erie);
check("no token: nothing sent", r.error === "token" && !seen.length, r);
check("a shared app token is refused", rb.setToken("app_0123456789abcdef").error === "shared" && rb.setToken("hello").error === "format");
r = rb.setToken(` ${TOKEN}\n`);
check("the user's token is taken, and not given back", r.token === true && !JSON.stringify(r).includes(TOKEN), r);
check("kept encrypted", !fs.readFileSync(file, "utf8").includes(TOKEN) && client().status().token);

for (const q of [{ state: "36", county: "" }, { state: "36", county: "%" }, { state: "36", county: "Er%" }, { state: "36", county: "E_ie" }, { state: "", county: "Erie" },
	{ state: "CA08", county: "York" }, { state: "36&stype=gmrs", county: "Erie" }, { state: "36", county: "Erie&state_id=" }, { state: ["36"], county: "Erie" }, undefined])
	r = await rb.search(q), r.error !== "place" && check(`refused: ${JSON.stringify(q)}`, false, r);
check("statewide, wildcard, Canadian and odd searches: nothing sent", !seen.length, seen);

r = await rb.search(erie);
const h = seen[0]?.headers ?? {};
check("one state and one county", seen[0]?.url === "/api/export.php?state_id=36&county=Erie", seen[0]?.url);
check("the token's header alone, and the app's name", h["x-rb-app-token"] === TOKEN && !h.authorization && h["user-agent"] === "N2UGS-CPS/1.2.3" && !seen[0].url.includes("rbuapp"), h);
check("a listing", r.rows?.length === 1 && r.left === 59, r);
r = await rb.search(erie);
check("within 10 seconds: nothing sent", r.error === "wait" && r.until === clock + 10e3 && seen.length === 1, r);
r = await client().search(erie);
check("nor after starting the app again", r.error === "wait" && seen.length === 1, r);
step();
const two = await Promise.all([rb.search(erie), rb.search(erie)]);
check("one at a time", two[1].error === "busy" && seen.length === 2, two[1]);
step();
r = await rb.search({ state: "36", county: "Erie County" });
check("Erie County is Erie", r.rows?.length === 1 && seen.at(-1).url.endsWith("county=Erie"), r);

const once = async (name, reply, want) => {
	step(3600e3);
	const n = seen.length;
	answer = () => reply;
	const x = await rb.search(erie);
	check(`${name}: ${want}, not sent again`, x.error === want && seen.length === n + 1 && !JSON.stringify(x).includes("rbuapp_"), x);
	return x;
};
await once("a redirect", [302, "", { Location: "/api/export.php?elsewhere" }], "redirect");
await once("401", [401, { error: "auth_invalid" }], "token");
await once("a revoked token", [403, { error: { code: "auth_revoked" } }], "token");
await once("a scope refused", [403, { code: "auth_scope_denied" }], "app");
await once("400", [400, { error: "bad" }], "place");
await once("500", [500, "oops"], "server");
await once("no JSON", [200, "<html>"], "server");
await once("an error in a 200", [200, { status: "error", error: "ua_mismatch" }], "app");
const said = async (name, reply, want) => check(`says: ${name}`, (await once(name, reply, "app")).answer === want, want);
await said("a name that doesn't match", [403, { status: "error", error: { code: "ua_mismatch", message: `Not for ${TOKEN}` } }], "HTTP 403 · ua_mismatch · Not for [token]");
await said("a bot check", [403, "<!DOCTYPE html><title>Just a moment...</title>", { "cf-mitigated": "challenge" }], "HTTP 403 · bot check page");
await said("an empty 403", [403, ""], "HTTP 403 · no JSON");
r = await once("429 for 90 s", [429, { error: "rate_limited" }, { "Retry-After": "90" }], "limited");
check("until then", r.until === clock + 90e3, r);
const n = seen.length;
step(89e3);
r = await client().search(erie);
check("Retry-After holds, after a restart too", r.error === "limited" && seen.length === n, r);
r = await once("429 until a date", [429, "", { "Retry-After": new Date(clock + 3600e3 + 7200e3).toUTCString() }], "limited");
check("two hours", r.until === clock + 7200e3, r.until - clock);
step(7200e3);
answer = () => [200, { count: 0, results: [] }];
r = await rb.search(erie);
check("nothing found", r.rows?.length === 0 && !r.error, r);
step();
answer = () => [200, { count: 3, results: [row(1), row(2, { County: "Kings" }), row(3, { "State ID": "42" }), row(4, { Frequency: "462.55" }), row(5, { County: "Niagara, Erie" })] }];
r = await rb.search(erie);
check("other counties, states and bands are dropped", r.rows?.map((x) => x["Rptr ID"]).join() === "1,5", r);
step();
answer = () => [200, { results: [row(2, { County: "Kings" })] }];
r = await rb.search(erie);
check("a county that didn't take: no statewide list", r.error === "county" && !r.rows, r);
for (const [county, listed, want] of [["Norfolk", "Norfolk City", 1], ["Richmond", "Richmond City", 0], ["Richmond City", "Richmond", 0], ["Richmond City", "Richmond City", 1], ["James City", "James City", 1]]) {
	step();
	answer = () => [200, { results: [row(1, { "State ID": "51", County: listed })] }];
	r = await rb.search({ state: "51", county });
	check(`${county}, Virginia, listed as ${listed}: ${want ? "it" : "not it"}`, (r.rows?.length ?? 0) === want, r);
}
step();
answer = () => [200, { results: Array.from({ length: 250 }, (_, i) => row(i, { Notes: "x", Lat: "42" })) }];
r = await rb.search(erie);
check("200 at most, and said", r.rows?.length === 200 && r.more, r.rows?.length);
check("only what a channel needs", !("Notes" in r.rows[0]) && !("Lat" in r.rows[0]), r.rows[0]);

clock = Date.parse("2027-01-02T00:00:05Z");
answer = () => [200, { results: [row(1)] }];
let sent = 0;
for (let i = 0; i < 65; i++, step()) if (!(await rb.search(erie)).error) sent++;
r = await client().search(erie);
check("60 a UTC day, after a restart too", sent === 60 && r.error === "day" && r.until === Date.parse("2027-01-03T00:00:00Z"), [sent, r]);
clock = r.until;
check("and again the next day", (await rb.search(erie)).left === 59);
step();
r = await client({ request: () => Promise.reject(new Error(`secret ${TOKEN}`)) }).search(erie);
check("offline, with no detail", r.error === "offline" && !JSON.stringify(r).includes("secret"), r);
rb.forget();
check("removed", !rb.status().token && !client().status().token);
r = client({ secrets: { ...secrets, available: () => false } }).setToken(TOKEN);
check("not kept where it can't be encrypted", r.token && !r.kept && !fs.readFileSync(file, "utf8").includes("token"), r);
server.close();
fs.rmSync(dir, { recursive: true });
check("the menu's states are the client's", MENU.length === 51 && MENU.every(([id]) => STATES.has(id)) && STATES.size === 51);
const all = MENU.flatMap(([id]) => countiesOf(id).map((n) => [id, n]));
check("3,143 counties, every state's", all.length === 3143 && MENU.every(([id]) => countiesOf(id).length) && countiesOf("99").length === 0, all.length);
check("known ones", countiesOf("36").includes("Erie") && countiesOf("36").length === 62 && countiesOf("48").length === 254 && countiesOf("24").includes("Baltimore City") && countiesOf("22").includes("Orleans"));
let bad = [], got = "";
const probe = createClient({ version: "1", file: path.join(os.tmpdir(), `rbcheck-${process.pid}.json`), secrets, now: () => (clock += 864e5), request: async (p) => ((got = p), { status: 200, body: '{"count":0,"results":[]}' }) });
probe.setToken(TOKEN);
for (const [state, county] of all) if ((await probe.search({ state, county })).error || new URLSearchParams(got.split("?")[1]).get("county") !== county) bad.push(county);
fs.rmSync(path.join(os.tmpdir(), `rbcheck-${process.pid}.json`));
check("every one of them can be searched, by its own name", !bad.length, bad);

// --- Channels and zones ---

const again = (m) => { const x = decode(encode(m)); return x.model ?? x; };
const fm = row(1, { TSQ: "D023" });
const many = row(2, { Frequency: "444.50000", "Input Freq": "449.50000", PL: "CSQ", Callsign: "W0TST", DMR: "Yes", "DMR Color Code": "7", "APCO P-25": "Yes", "P-25 NAC": "2A3", NXDN: "Yes",
	"System Fusion": "Yes", "D-Star": "Yes", M17: "Yes", "M17 CAN": "3", Tetra: "Yes" });
let m = empty();
const sys = JSON.stringify(m.w2systems ?? []);
check("modes", modesOf(many).join() === "FM,DMR,P25,NXDN,YSF,M17,D-STAR" && !modesOf(row(1, { "FM Analog": "No" })).length, modesOf(many));
check("tones", toneOf("CSQ").tone === "" && toneOf("107.2").tone === "107.2" && toneOf("D023").tone === "D023N" && toneOf("weird").bad);
check("the listing's page", listingUrl(fm) === "https://www.repeaterbook.com/repeaters/details.php?state_id=36&ID=1");
r = importRepeaters(m, [{ row: fm, mode: "FM" }, ...modesOf(many).map((mode) => ({ row: many, mode }))], { zone: "Erie", tx: true });
m = again(m);
const c = m.channels[0];
check("FM: output received, input sent, PL up, TSQ down", c.rxHz === 146940000 && c.txHz === 146340000 && c.txTone === "107.2" && c.rxTone === "D023N" && c.mode === "fm" && !c.rxOnly && c.bw === 25, c);
const by = (kind, mode = "dmr") => m.channels.find((x) => x.rxHz === 444500000 && (x.kind || 0) === kind && x.mode === mode);
check("DMR color code", by(0)?.colorCode === 7 && by(0).contact == null, by(0));
check("P25 NAC, transmit allowed", by(2)?.params.rxNac === 0x2A3 && by(2).params.txNac === 0x2A3 && by(2).tagTx, by(2));
check("NXDN 4800", by(4)?.params.rate9600 === false && by(4).tagTx);
check("M17 CAN, YSF, D-STAR", by(7)?.params.can === 3 && !!by(6) && !!by(9));
check("names: 16 at most, all different", new Set(m.channels.map((x) => x.name)).size === 8 && m.channels.every((x) => x.name.length <= 16 && x.name), m.channels.map((x) => x.name));
check("one zone with all 8", m.zones.length === 1 && m.zones[0].name === "Erie" && m.zones[0].channels.length === 8 && r.counts.zones === 1, m.zones);
check("no personality or system made", JSON.stringify(m.w2systems ?? []) === sys && !m.systems.length && m.channels.every((x) => !(x.w2sys >= 0)), m.w2systems);
check("known again", !!existing(m, fm, "FM") && !!existing(m, many, "P25") && !existing(m, row(9, { PL: "88.5" }), "FM"));
r = importRepeaters(m, [{ row: fm, mode: "FM" }], { zone: "Erie" });
check("again: nothing twice", r.have === 1 && r.counts.channels === 0 && m.channels.length === 8 && m.zones[0].channels.length === 8, r);
r = importRepeaters(m, [{ row: fm, mode: "FM" }], { zone: "Trip" });
check("the same channel in another zone", m.channels.length === 8 && m.zones[1].channels[0] === m.channels[0]);
m = empty();
importRepeaters(m, [{ row: fm, mode: "FM" }], {});
check("no zone when none is wanted", m.channels.length === 1 && !m.zones.length);
const rx = (x, opts) => { const k = empty(); const q = importRepeaters(k, [{ row: x, mode: modesOf(x)[0] }], opts); return [again(k).channels[0], q]; };
check("receive only when asked", rx(fm, { tx: false })[0].rxOnly);
check("no input listed: receive only, and said", rx(row(1, { "Input Freq": "" }), {})[0].rxOnly && rx(row(1, { "Input Freq": "" }), {})[1].notes[0].code === "listen");
check("420-430 MHz: receive only", rx(row(1, { Frequency: "429.5", "Input Freq": "424.5" }), {})[0].rxOnly);
check("an odd tone is left out, and said", rx(row(1, { PL: "?" }), {})[0].txTone === "" && rx(row(1, { PL: "?" }), {})[1].notes[0].code === "tone");
m = empty();
importRepeaters(m, Array.from({ length: 90 }, (_, i) => ({ row: row(i, { PL: String(70 + i) }), mode: "FM" })), { zone: "Full" });
check("over 80: a second zone", m.zones.map((z) => z.channels.length).join() === "80,10" && new Set(m.channels.map((x) => x.name)).size === 90, m.zones.length);
process.exit(failed ? 1 : 0);
