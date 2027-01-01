// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The RadioReference import from end to end without RadioReference: the client, through the real relay's code, to a
// pretend database (testdata/rr_pretend.mjs), and what each type of system becomes in a saved and reopened codeplug.
// Run from the repository root:
//
//     node tools/check_rrsystem.mjs
import relay from "../server/rr-relay/worker.js";
import { pretend, KEY, USER, PASS, SYSTEMS } from "./testdata/rr_pretend.mjs";
import { RadioReference, parseSoap, mhzToHz, expired, distanceKm, relayUrl, RELAY } from "../static/js/codeplug/sources/radioreference.js";
import { profile, usableProfile, already, importSystem, startSites, startGroups, overLimits, room, nxdnPlan, sortSites } from "../static/js/codeplug/rrsystem.js";
import { importChannels, mayTransmit } from "../static/js/codeplug/rr.js";
import { empty, encode, decode, numberAll, validate } from "../static/js/codeplug/model.js";
import { CodeplugImage } from "../static/js/codeplug/image.js";
import { snapshot, restore } from "../static/js/editor/undo.js";

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${typeof got === "string" ? got : JSON.stringify(got)}`));
	if (!ok) failed++;
};
const again = (m) => { numberAll(m); return decode(CodeplugImage.from(encode(m).bytes)); };

globalThis.fetch = async (url, o) => { const r = pretend(o.body); return new Response(r.text, { status: r.status }); };
const env = { RR_APP_KEY: KEY };
const rr = new RadioReference({ url: "https://relay.test/", fetch: (u, o) => relay.fetch(new Request(u, { ...o, cache: undefined, referrerPolicy: undefined, credentials: undefined, headers: { ...o.headers, Origin: "null" } }), env) });
const refused = async (fn) => { try { await fn(); return ""; } catch (e) { return e.code; } };

// 1. The answers' XML
check("nil, arrays, entities, references", JSON.stringify(parseSoap('<E:Envelope><E:Body><n:aResponse><return href="#1"/></n:aResponse><multiRef id="1"><a xsi:nil="true"/><b SOAP-ENC:arrayType="x[1]"><item><c>Fire &amp;amp; EMS</c></item></b><d><![CDATA[<1>]]></d></multiRef></E:Body></E:Envelope>')) === '{"a":null,"b":[{"c":"Fire & EMS"}],"d":"<1>"}');
check("an empty array", JSON.stringify(parseSoap('<Body><xResponse><return SOAP-ENC:arrayType="x[0]" xsi:type="SOAP-ENC:Array"/></xResponse></Body>')) === "[]");
check("frequencies exact", mhzToHz("851.0125") === 851012500 && mhzToHz("154.44500") === 154445000 && mhzToHz("0.00000") === 0 && mhzToHz("x") === 0 && mhzToHz("460.0187500") === 460018750);
check("a subscription's end", expired("12-28-2026", new Date(2026, 11, 29, 12)) && !expired("12-29-2026", new Date(2026, 11, 29, 12)) && expired("2026-01-02", new Date(2026, 11, 29)) && !expired("Feed Provider"));
check("distance", Math.abs(distanceKm({ lat: 40, lon: -75 }, { lat: 41, lon: -75 }) - 111.2) < 0.2 && distanceKm(null, { lat: 1, lon: 1 }) === null);
globalThis.location = { hostname: "www.flashmydm32.com" };
globalThis.localStorage = { getItem: () => "http://localhost:9/" };
const live = relayUrl();
globalThis.location = { hostname: "localhost" };
const dev = relayUrl();
globalThis.localStorage = { getItem: () => "https://evil.test/" };
check("another relay only from and to one's own computer", live === RELAY && dev === "http://localhost:9/" && relayUrl() === RELAY);

// 2. Signing in and finding
check("a wrong password", await refused(() => rr.signIn(USER, "nope")) === "sign_in" && !rr.signedIn);
check("no Premium", await refused(() => rr.signIn("basicuser", "x")) === "premium" && !rr.signedIn);
await rr.signIn(USER, PASS);
check("signed in, the password out of reach", rr.signedIn && !JSON.stringify(rr).includes(PASS) && !Object.values(rr).includes(PASS));
check("no such ZIP", await refused(() => rr.zip("00001")) === "no_zip");
const zip = await rr.zip("19999");
check("a ZIP's county, systems, groups and agencies", zip.name === "Sample" && zip.systems.length === 12 && zip.groups.length === 2 && zip.agencies[0].name === "Sampleton City" && zip.at.lat === 40);
check("systems carry their type", zip.systems[0].type === "Project 25" && zip.systems[0].flavor === "Phase II", zip.systems[0]);
check("country, state, county", (await rr.countries()).length === 2 && (await rr.states(1))[0].id === 42 && (await rr.state(42)).systems.length === 2);

// 3. Types
const load = {};
for (const sid of Object.keys(SYSTEMS)) load[sid] = await rr.loadSystem(Number(sid));
const fam = (sid) => { const s = load[sid], p = usableProfile(profile(s), s.sites); return `${p.family}/${p.as}${p.voice ? `/${p.voice}` : ""}${p.why ? `/${p.why}` : ""}`; };
const WANT = { 101: "p25/p25", 102: "capplus/t3", 103: "dmr/freqs/dmr/no_lcn", 104: "conplus/t3", 105: "dmr/freqs/dmr", 106: "t3/t3", 107: "capmax/t3", 108: "nxdnc/nxdn", 109: "nxdnd/freqs/nxdn", 110: "analog/freqs/fm", 111: "analog/freqs/p25", 112: "none/none", 113: "none/none", 114: "p25/p25", 115: "xpt/t3" };
for (const [sid, want] of Object.entries(WANT)) check(`${load[sid].name}: ${want}`, fam(sid) === want, fam(sid));
check("unknown words: receive-only FM", profile({ type: "New thing" }).voice === "fm");

// 4. Import, save, reopen
const where = { at: zip.at, county: "Sample" };
function run(sid, m = empty(), over = {}) {
	const sys = load[sid], prof0 = profile(sys), have = already(m, sys, prof0);
	const sites = over.sites ?? startSites(sys, prof0, have, where), prof = usableProfile(prof0, sites);
	const groups = over.groups ?? startGroups(sys, prof, have, () => true).groups;
	const r = importSystem(m, sys, prof, { sites, groups, drop: over.drop });
	return { m, r, prof, back: again(m), bad: validate(m).filter((p) => p.level === "error"), sites, groups };
}
{
	const { m, r, back, bad, sites } = run(101);
	const x = back.systems[0], c = back.channels;
	check("P25: the near site only", sites.length === 1 && sites[0].name === "Downtown");
	check("P25: identity", x.fields.wacn === 0xBEE00 && x.fields.sysid === 0x2A1 && x.fields.ccNac === 0x2A2 && x.tx === false, x.fields);
	check("P25: control channels", x.entries.filter((e) => e.cls === 0 && e.control).map((e) => e.rxHz).join() === "852012500,852262500", x.entries);
	check("P25: talkgroups, not the old or the encrypted", c.map((y) => y.contact.id).join() === "1001,1002,2001" && c.every((y) => !y.tagTx && y.system === x && y.kind === 3));
	check("P25: a zone per category, named", back.zones.map((z) => z.name).join() === "Fire & EMS,Police", back.zones.map((z) => z.name));
	check("P25: nothing wrong with it", !bad.length, bad);
	check("P25: says so", r.notes.some((n) => n.code === "partial") && r.counts.channels === 3 && !r.updated);
	m.contacts.find((y) => y.id === 1001).name = "Mine";
	const two = run(101, m, { groups: load[101].groups.filter((g) => [1001, 2002].includes(g.id)) });
	check("again: updated, the owner's name kept, nothing doubled", two.r.updated && two.back.systems.length === 1 && two.back.channels.length === 4 && two.back.contacts.some((y) => y.name === "Mine") && two.back.zones.length === 2);
	const before = JSON.stringify(m.systems[0].fields), s = snapshot(m);
	importSystem(m, { ...load[101], sites: [load[101].sites[0]] }, profile(load[101]), { sites: [load[101].sites[0]], groups: [] });
	const changed = JSON.stringify(m.systems[0].fields) !== before;
	restore(m, s);
	check("an update undone whole", changed && JSON.stringify(m.systems[0].fields) === before && m.systems[0].entries.length === 3);
	const three = run(101, m, { groups: load[101].groups.filter((g) => g.id === 1001), drop: true });
	check("again, dropping the rest", three.back.channels.length === 1 && three.back.contacts.length === 1 && three.r.counts.dropped === 3, three.r);
	check("what's here is ticked", startGroups(load[101], profile(load[101]), already(m, load[101], profile(load[101])), () => false).groups.map((g) => g.id).join() === "1001");
}
{
	const { back, bad, groups } = run(102);
	const x = back.systems[0];
	check("Capacity Plus: repeaters, color code, listen only", x.fields.capacityPlus && x.fields.colorCode === 3 && x.tx === false && x.entries.map((e) => `${e.chan}:${e.rxHz}`).join() === "1:451012500,2:452012500,3:453012500", x);
	check("Capacity Plus: a group above 254 isn't offered", groups.length === 1 && back.channels[0].contact.id === 5 && !bad.length, bad);
}
{
	const { back, bad, groups } = run(115);
	const x = back.systems[0];
	check("Hytera XPT: repeaters with their own color codes, listen only", x.fields.xpt && !x.fields.capacityPlus && x.tx === false && x.entries.map((e) => `${+e.control}${e.chan}:${e.rxHz}:${e.cc}`).join() === "11:454012500:3,12:455012500:9", x.entries);
	check("Hytera XPT: its talkgroups", groups.length === 1 && back.channels[0].contact.id === 52 && !bad.length, bad);
}
{
	const { r, back, bad } = run(103);
	check("Capacity Plus without numbers: receive-only channels, and why", back.systems.length === 0 && back.channels.length === 2 && back.channels.every((c) => c.rxOnly && c.colorCode === 5 && c.mode === "dmr") && back.contacts[0].id === 6 && r.notes.some((n) => n.code === "no_lcn") && !bad.length, r);
}
{
	const { back, bad } = run(104);
	const x = back.systems[0];
	check("Connect Plus: one site, its control channel", x.fields.connectPlus && !x.fields.capacityPlus && x.entries.length === 2 && x.entries.filter((e) => e.control).length === 1 && x.entries[0].rxHz === 461012500 && !bad.length, [x.entries, bad]);
}
{
	const { back, bad } = run(106);
	const x = back.systems[0];
	check("Tier III: both sites' control channels first", x.entries.map((e) => `${+e.control}${e.chan}`).join() === "111,113,012" && x.fields.learnSystem && x.fields.model === 1 && !bad.length, [x.entries, x.fields, bad]);
	const y = run(107).back.systems[0];
	check("Capacity Max: a control channel with no number still counts", y.entries.length === 1 && y.entries[0].control && y.entries[0].rxHz === 451700000);
}
{
	const { back, bad } = run(108);
	const c = back.channels[0];
	check("NXDN: a trunked channel on the control channel", back.channels.length === 1 && c.kind === 4 && c.rxHz === 155000000 && c.params.trunk && c.params.trunkAll && c.params.rate9600 && c.params.rxRan === 7 && c.rxOnly, c.params);
	check("NXDN: its channel plan worked out", c.params.planSpacingHz === 12500 && c.params.planBaseHz === 153750000 && !bad.length, c.params);
	check("NXDN: no plan from numbers off the line", nxdnPlan({ freqs: [{ hz: 155e6, chan: 1 }, { hz: 156e6, chan: 2 }, { hz: 156.1e6, chan: 9 }] }) === null);
	const twice = run(108, back);
	check("NXDN: again adds nothing", twice.back.channels.length === 1);
	const idas = run(109).back.channels;
	check("IDAS: receive-only channels", idas.length === 2 && idas.every((y) => y.kind === 4 && !y.params.trunk && y.rxOnly && y.params.rxRan === 9));
}
{
	const a = run(110).back, b = run(111).back;
	check("Type II: FM channels, no talkgroups", a.channels.length === 2 && a.channels.every((c) => c.mode === "fm" && !c.kind && c.rxOnly) && !a.contacts.length);
	check("Type II with mostly digital voice: P25 channels with the NAC", b.channels.length === 1 && b.channels[0].kind === 2 && b.channels[0].params.rxNac === 0x3B0);
	check("TETRA: nothing", run(113).back.channels.length === 0);
}

// 5. A system bigger than the radio
{
	const sys = load[114], prof = profile(sys), m = empty(), have = already(m, sys, prof);
	const tryIt = (pick) => { const s = snapshot(m); const r = importSystem(m, sys, prof, pick); const o = overLimits(m, prof, r); restore(m, s); return o; };
	const all = tryIt({ sites: sys.sites, groups: sys.groups });
	check("all of it is over, and says of what", all.over.includes("area") && all.over.includes("channels") && all.over.includes("contacts"), all);
	check("trying changes nothing", !m.channels.length && !m.systems.length && !m.contacts.length && !m.zones.length);
	const sites = startSites(sys, prof, have, where);
	check("starts with the 8 nearest sites", sites.length === 8 && sites[0].number === 1 && sortSites(sys.sites, { lat: 46, lon: -75 })[0].number === 60);
	let tries = 0;
	const t0 = Date.now(), g = startGroups(sys, prof, have, (groups) => { tries++; return !tryIt({ sites, groups }).over.length; });
	const fit = tryIt({ sites, groups: g.groups });
	check(`starts with the categories that fit (${g.groups.length} talkgroups, ${tries} tries, ${Date.now() - t0} ms)`, !g.all && g.groups.length >= 50 && g.groups.length % 50 === 0 && !fit.over.length, fit);
	const r = importSystem(m, sys, prof, { sites, groups: g.groups });
	check("and that saves", again(m).channels.length === g.groups.length && r.counts.zones === g.groups.length / 50);
	check("room is counted", room(m).channels.used === g.groups.length);
}

// 6. Ordinary frequencies
{
	const m = empty(), sections = [];
	for (const g of zip.groups) sections.push({ name: g.name, rows: await rr.loadFrequencies(g.id) });
	const rows = sections.flatMap((s) => s.rows);
	check("only the Ham-tagged one may transmit", rows.filter(mayTransmit).map((r) => r.name).join() === "Ham Rpt");
	const keep = sections.map((s) => ({ ...s, rows: s.rows.filter((r) => !r.old) }));
	const r = importChannels(m, keep, { zoneName: "Sample" });
	const back = again(m), by = (n) => back.channels.find((c) => c.name === n);
	check("a zone per group", back.zones.map((z) => `${z.name} ${z.channels.length}`).join() === "Fire 2,Mixed bag 3", back.zones.map((z) => z.name));
	check("FM with its tone", by("Fire Disp").rxTone === "114.8" && by("Fire Disp").rxOnly && by("Fire Disp").bw === 12.5);
	check("P25 with its NAC", by("Fire P25").kind === 2 && by("Fire P25").params.rxNac === 0x293);
	check("a ham repeater may transmit on its input", !by("Ham Rpt").rxOnly && by("Ham Rpt").txHz === 146235000 && by("Ham Rpt").txTone === "D023N");
	check("DMR: color code, slot, talkgroup", by("Works").colorCode === 3 && by("Works").timeslot === 2 && by("Works").contact.id === 100);
	check("NXDN with its RAN", by("Farm").kind === 4 && by("Farm").params.rxRan === 5);
	check("AM left out, and said", !by("Tower") && r.notes.find((n) => n.code === "mode")?.n === 1);
	const two = importChannels(m, keep, { zoneName: "Sample" });
	check("again adds nothing", two.counts.channels === 0 && m.channels.length === 5 && m.contacts.length === 1);
	const quiet = empty();
	importChannels(quiet, keep, { hamTx: false });
	check("receive only throughout when asked", quiet.channels.every((c) => c.rxOnly));
	check("an agency's", (await rr.loadFrequencies((await rr.agency(5)).groups[0].id))[0].name === "City Fire");
}
rr.forget();
check("forgotten", !rr.signedIn && await refused(() => rr.zip("19999")) !== "");
console.log(failed ? `${failed} FAILED` : "all passed");
process.exit(failed ? 1 : 0);
