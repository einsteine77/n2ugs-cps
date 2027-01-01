// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// A pretend RadioReference: made-up places, systems of every type and frequencies, answered as its SOAP API does.
// Nothing here is from RadioReference's database. pretend(body): {status, text} for a request the relay sent

export const KEY = "made-up-app-key", USER = "sampleuser", PASS = "sample&pass";
const TYPES = [[1, "Motorola"], [2, "EDACS"], [3, "LTR"], [4, "MPT-1327"], [8, "Project 25"], [11, "DMR"], [12, "NXDN"], [13, "TETRA"], [14, "Mystery"]];
const FLAVORS = [[1, 1, "Type II"], [2, 1, "Standard"], [3, 1, "Standard"], [4, 1, "Standard"], [8, 1, "Phase I"], [8, 2, "Phase II"], [11, 1, "Motorola Capacity Plus Single Site (Rest Channel)"], [11, 2, "Motorola Connect Plus (TRBO)"],
	[11, 3, "Motorola Linked Capacity Plus (Multi Site)"], [11, 4, "Tier 3 Standard"], [11, 5, "Motorola Capacity Max"], [11, 6, "Hytera XPT"], [12, 1, "NEXEDGE 4800"], [12, 2, "NEXEDGE 9600"], [12, 3, "Icom IDAS Type-D"], [13, 1, "Standard"], [14, 1, "Standard"]];
const VOICES = [[1, 1, "Analog"], [1, 2, "Analog and APCO-25 Common Air Interface"], [1, 3, "APCO-25 Common Air Interface Exclusive"], [2, 1, "Analog"], [2, 2, "ProVoice Exclusive"], [3, 1, "Analog"], [4, 1, "Analog"], [8, 1, "APCO-25 Common Air Interface Exclusive"], [11, 1, "DMR"], [12, 1, "NXDN Digital Voice (AMBE)"], [13, 1, "TETRA"], [14, 1, "Analog"]];

const f = (freq, use = "", lcn = 0, colorCode = "", ch_id = "") => ({ lcn, freq, use, colorCode, ch_id });
const site = (siteId, siteNumber, siteDescr, siteFreqs, more = {}) => ({ siteId, siteNumber, siteDescr, rfss: 1, nac: "", ran: "", siteCt: "Sample", lat: 0, lon: 0, tdma_cc: 0, siteFreqs, ...more });
const tg = (tgDec, tgAlpha, tgCid = 1, tgMode = "D", enc = 0, tag = "Fire Dispatch") => ({ tgId: tgDec, tgDec, tgDescr: `${tgAlpha} long`, tgAlpha, tgMode, enc, tags: [{ tagId: 1, tagDescr: tag }], tgCid, tgSort: tgDec });
const CATS = [{ tgCid: 2, tgCname: "Police", tgSort: 2 }, { tgCid: 1, tgCname: "Fire &amp; EMS", tgSort: 1 }];
const DMR_SITE = [f("451.0125", "", 1, 3), f("452.0125", "", 2, 3), f("453.0125", "", 3, 3)];

export const SYSTEMS = {
	101: { sName: "Sample County Public Safety System", sType: 8, sFlavor: 2, sVoice: 1, sysid: [{ sysid: "2A1", ct: "", wacn: "BEE00", model: "" }], cats: CATS,
		sites: [site(1, 1, "Far Hill", [f("851.0125", "d"), f("851.5125")], { nac: "2A1", lat: 42.9, lon: -76.0, siteCt: "Other" }),
			site(2, 2, "Downtown", [f("852.0125", "d"), f("852.2625", "a"), f("853.0")], { nac: "2A2", lat: 40.01, lon: -75.02 })],
		groups: [tg(1001, "FD Dispatch"), tg(1002, "FD Ops", 1, "T"), tg(1003, "FD Old", 1, "D", 0, "Deprecated"), tg(2001, "PD Dispatch", 2, "Te", 1), tg(2002, "PD Tac Secure Channel", 2, "TE", 2)] },
	102: { sName: "Sample Works", sType: 11, sFlavor: 1, sVoice: 1, cats: CATS, sites: [site(3, 1, "Plant", DMR_SITE)], groups: [tg(5, "Works"), tg(300, "Too high")] },
	103: { sName: "Sample Unnumbered", sType: 11, sFlavor: 1, sVoice: 1, cats: [], sites: [site(4, 1, "Plant", [f("451.1125", "", 0, 5), f("452.1125", "", 0, 5)])], groups: [tg(6, "Yard", 0)] },
	104: { sName: "Sample Connect", sType: 11, sFlavor: 2, sVoice: 1, cats: CATS, sites: [site(5, 1, "North", [f("461.0125", "d", 1, 2), f("462.0125", "", 2, 2)]), site(6, 2, "South", [f("463.0125", "d", 1, 2)])], groups: [tg(77, "Buses")] },
	105: { sName: "Sample Linked", sType: 11, sFlavor: 3, sVoice: 1, cats: CATS, sites: [site(7, 1, "East", [f("464.0125", "", 1, 4)])], groups: [tg(78, "Taxis")] },
	106: { sName: "Sample Tier", sType: 11, sFlavor: 4, sVoice: 1, cats: CATS, sysid: [{ sysid: "1", ct: "", wacn: "", model: "Small" }],
		sites: [site(8, 1, "A", [f("451.5", "d", 11, 1), f("452.5", "", 12, 1)]), site(9, 2, "B", [f("451.6", "d", 13, 1)])], groups: [tg(90000, "Rail")] },
	107: { sName: "Sample Max", sType: 11, sFlavor: 5, sVoice: 1, cats: CATS, sites: [site(10, 1, "A", [f("451.7", "d", 0, 1)])], groups: [tg(91, "Port")] },
	108: { sName: "Sample Nexedge", sType: 12, sFlavor: 2, sVoice: 1, cats: CATS, sites: [site(11, 1, "Ridge", [f("155.0", "d", 0, "", 100), f("155.125", "", 0, "", 110), f("155.25", "", 0, "", 120)], { ran: 7 })], groups: [tg(12, "School")] },
	109: { sName: "Sample Idas", sType: 12, sFlavor: 3, sVoice: 1, cats: CATS, sites: [site(12, 1, "Ridge", [f("155.5", "", 1), f("155.6", "", 2)], { ran: 9 })], groups: [tg(13, "Farm")] },
	110: { sName: "Sample Type II", sType: 1, sFlavor: 1, sVoice: 1, cats: CATS, sites: [site(13, 0, "Tower", [f("854.0125", "d"), f("855.0125")])], groups: [tg(16, "Parks", 1, "A")] },
	111: { sName: "Sample Mixed", sType: 1, sFlavor: 1, sVoice: 2, cats: CATS, sites: [site(14, 0, "Tower", [f("856.0125", "d")], { nac: "3B0" })], groups: [tg(16, "Parks", 1, "A"), tg(32, "Fire", 1, "D"), tg(48, "Police", 2, "D")] },
	112: { sName: "Sample Edacs Voice", sType: 2, sFlavor: 1, sVoice: 2, cats: CATS, sites: [site(15, 1, "Tower", [f("857.0125", "d")])], groups: [tg(16, "Parks")] },
	113: { sName: "Sample Tetra", sType: 13, sFlavor: 1, sVoice: 1, cats: CATS, sites: [site(16, 1, "Tower", [f("422.0125", "d")])], groups: [tg(16, "Parks")] },
	115: { sName: "Sample Xpt", sType: 11, sFlavor: 6, sVoice: 1, cats: CATS, sites: [site(15, 1, "Mill", [f("454.0125", "", 1, 3), f("455.0125", "", 2, 9)])], groups: [tg(52, "Mill"), tg(300, "Too high")] },
	114: { sName: "Sample Statewide P25", sType: 8, sFlavor: 1, sVoice: 1, sysid: [{ sysid: "3C4", ct: "", wacn: "BEE01", model: "" }], cats: Array.from({ length: 30 }, (_, i) => ({ tgCid: i + 1, tgCname: `Region ${i + 1}`, tgSort: i })),
		sites: Array.from({ length: 60 }, (_, i) => site(100 + i, i + 1, `Site ${i + 1}`, [f((851 + i / 40).toFixed(4), "d"), f((856 + i / 40).toFixed(4), "a")], { nac: "3C4", lat: 40 + i / 10, lon: -75 })),
		groups: Array.from({ length: 1500 }, (_, i) => tg(3000 + i, `Group ${i + 1}`, 1 + Math.floor(i / 50))) },
};
const freq = (scid, sort, out, alpha, mode, more = {}) => ({ fid: scid * 100 + sort, out, in: 0, callsign: "", descr: `${alpha} long`, alpha, tone: "", colorCode: "", tg: "", slot: "", mode, enc: 0, class: "", tags: [{ tagId: 1, tagDescr: "Public Works" }], scid, sort, ...more });
const FREQS = {
	11: [freq(11, 1, "155.01", "Fire Disp", 2, { tone: "114.8 PL" }), freq(11, 2, "155.02", "Fire Old", 2, { tags: [{ tagId: 9, tagDescr: "Deprecated" }] }), freq(11, 3, "155.03", "Fire P25", 4, { tone: "293 NAC" })],
	12: [freq(12, 1, "146.835", "Ham Rpt", 1, { in: "146.235", tone: "023 DPL", tags: [{ tagId: 3, tagDescr: "Ham" }] }), freq(12, 2, "453.125", "Works", 5, { colorCode: "3", tg: "100", slot: "2" }), freq(12, 3, "118.1", "Tower", 6), freq(12, 4, "154.9", "Farm", 7, { tone: "5 RAN" })],
	21: [freq(21, 1, "154.31", "City Fire", 2)],
};
const cat = (cid, cName, subcats) => ({ cid, cName, subcats: subcats.map(([scid, scName]) => ({ scid, scName, sids: [] })) });
const row = (sid) => { const { sName, sType, sFlavor, sVoice } = SYSTEMS[sid]; return { sid, sName, sType, sFlavor, sVoice, sCity: "Sampleton", lastUpdated: "" }; };

const ANSWERS = {
	getUserData: () => ({ username: USER, subExpireDate: "12-31-2099" }),
	getCountryList: () => [{ coid: 1, countryName: "United States", countryCode: "US" }, { coid: 2, countryName: "Canada", countryCode: "CA" }],
	getCountryInfo: () => ({ coid: 1, countryName: "United States", stateList: [{ stid: 42, stateName: "Samplevania", stateCode: "SV" }] }),
	getStateInfo: () => ({ stid: 42, stateName: "Samplevania", trsList: [row(114), row(113)], agencyList: [], countyList: [{ ctid: 9, countyName: "Sample" }, { ctid: 10, countyName: "Other" }] }),
	getZipcodeInfo: (a) => (a.zipcode === 19999 ? { zipCode: 19999, lat: 40, lon: -75, city: "Sampleton", stid: 42, ctid: 9 } : null),
	getCountyInfo: () => ({ ctid: 9, countyName: "Sample", stid: 42, cats: [cat(1, "County", [[11, "Fire"], [12, "Mixed bag"]])], trsList: Object.keys(SYSTEMS).filter((s) => s < 113).map(row), agencyList: [{ aid: 5, aName: "Sampleton City", aType: 1 }] }),
	getAgencyInfo: () => ({ aid: 5, agencyName: "Sampleton City", cats: [cat(2, "City", [[21, "City Fire"]])] }),
	getSubcatFreqs: (a) => FREQS[a.scid] ?? [],
	getMode: () => [[1, "FM"], [2, "FMN"], [3, "AM"], [4, "P25"], [5, "DMR"], [6, "AM"], [7, "NXDN48"]].map(([mode, modeName]) => ({ mode, modeName })),
	getTrsType: () => TYPES.map(([sType, sTypeDescr]) => ({ sType, sTypeDescr })),
	getTrsFlavor: () => FLAVORS.map(([sType, sFlavor, sFlavorDescr]) => ({ sType, sFlavor, sFlavorDescr })),
	getTrsVoice: () => VOICES.map(([sType, sVoice, sVoiceDescr]) => ({ sType, sVoice, sVoiceDescr })),
	getTrsDetails: ({ sid }) => { const { sites, cats, groups, ...d } = SYSTEMS[sid]; return d; },
	getTrsSites: ({ sid }) => SYSTEMS[sid].sites,
	getTrsTalkgroupCats: ({ sid }) => SYSTEMS[sid].cats,
	getTrsTalkgroups: ({ sid }) => SYSTEMS[sid].groups,
};

const esc = (s) => String(s).replace(/[&<>]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;" })[c]);
const node = (name, v) => (v == null ? `<${name} xsi:nil="true"/>`
	: Array.isArray(v) ? `<${name} SOAP-ENC:arrayType="tns:x[${v.length}]" xsi:type="SOAP-ENC:Array">${v.map((x) => node("item", x)).join("")}</${name}>`
	: typeof v === "object" ? `<${name} xsi:type="tns:x">${Object.entries(v).map(([k, x]) => node(k, x)).join("")}</${name}>`
	: `<${name} xsi:type="xsd:string">${esc(v)}</${name}>`);
const wrap = (s) => `<?xml version="1.0" encoding="ISO-8859-1"?><SOAP-ENV:Envelope xmlns:SOAP-ENV="x" xmlns:SOAP-ENC="y"><SOAP-ENV:Body>${s}</SOAP-ENV:Body></SOAP-ENV:Envelope>`;
const unesc = (s) => s.replace(/&#(\d+);/g, (_, n) => String.fromCharCode(n));

export function pretend(body) {
	const op = /<tns:(\w+)>/.exec(body)[1];
	const field = (n) => unesc(new RegExp(`<${n} [^>]*>([^<]*)<`).exec(body)?.[1] ?? "");
	const fault = (text) => ({ status: 500, text: wrap(`<SOAP-ENV:Fault><faultcode>1</faultcode><faultstring>${text}</faultstring></SOAP-ENV:Fault>`) });
	if (op !== "getCountryList") {
		if (field("appKey") !== KEY) return fault("Invalid appKey");
		if (field("username") === "basicuser") return fault("Premium subscription required");
		if (field("username") !== USER || field("password") !== PASS) return fault("Invalid username or password");
	}
	const args = Object.fromEntries([...body.matchAll(/<(\w+) xsi:type="xsd:int">(\d+)</g)].map((m) => [m[1], Number(m[2])]));
	if (args.sid && !SYSTEMS[args.sid]) return fault("No such system");
	return { status: 200, text: wrap(`<ns1:${op}Response xmlns:ns1="z">${node("return", ANSWERS[op](args))}</ns1:${op}Response>`) };
}
