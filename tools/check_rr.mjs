// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// The EZ Importer (static/js/codeplug/rr.js): a P25 system's sites table pasted by itself, and conventional DMR rows'
// color code, talkgroup and slot. The systems and frequencies are made up. Run from the repository root:
//
//     node tools/check_rr.mjs
import { decode, empty, encode } from "../static/js/codeplug/model.js";
import { CodeplugImage } from "../static/js/codeplug/image.js";
import { importRr, importRrSystem, parseRr, parseRrSystem, parseRrTone, RrError } from "../static/js/codeplug/rr.js";

let failed = 0;
const check = (name, ok) => {
	console.log((ok ? "ok   " : "FAIL ") + name);
	if (!ok) failed++;
};
const again = (m) => decode(CodeplugImage.from(encode(m).bytes));

// 1. The sites table alone, "c" after a control channel
{
	const text = "RFSS\tSite\tName\tCounty\tFreqs\n" +
		"1 (1)\t001 (1)\tNorth Hill\tSample\t851.0125\t851.5125c\t852.0125c\n" +
		"1 (1)\t002 (2)\tSouth Hill\tSample\t853.0125c\t853.5125\n";
	const sp = parseRrSystem(text);
	check("a sites table alone is a P25 system", sp?.proto === "p25" && sp.partial === true && sp.sites.length === 2);
	check("its control channels", JSON.stringify(sp?.sites.map((s) => s.control)) === "[[851512500,852012500],[853012500]]");
	check("its IDs are any", sp?.wacn === null && sp?.sysid === null && sp?.ccNac === null);
	const m = empty();
	const r = importRrSystem(m, sp, { name: "Sample P25" });
	check("imported: 2 sites, 3 control channels", r.counts.sites === 2 && r.counts.controls === 3);
	check("under the name given", r.counts.system === "Sample P25");
	importRrSystem(m, sp, { name: "Sample P25" });
	check("the same name again updates it", m.w2systems.length === 1);
	importRrSystem(m, sp, { name: "RadioReference" });
	importRrSystem(m, sp, {});
	check("no name typed never replaces a system", m.w2systems.map((x) => x.name).join() === "Sample P25,RR P25,RR P25 2");
	const s = again(m).systems[0];
	check("and written to the codeplug, listen only", s.entries.filter((e) => e.control).length === 3 && s.tx === false);
}
// ... and as the newer page's cards
{
	const sp = parseRrSystem("RFSS 1\nSITE 001\nNorth Hill\nNAC 2A1\n851.0125\n851.5125\nCTRL\n");
	check("a site's card alone", sp?.proto === "p25" && sp.sites.length === 1 && sp.sites[0].control[0] === 851512500 && sp.ccNac === 0x2A1);
}
// Not taken for a system: a county's table, a talkgroup table, other text
{
	check("a frequency table is not a system", parseRrSystem("Frequency\tTone\tAlpha Tag\tMode\n155.010\tCSQ\tFire\tFMN\n") === null);
	check("a talkgroup table is not a system", parseRrSystem("DEC\tHEX\tMode\tAlpha Tag\n101\t065\tD\tFire\n") === null);
	let code = "";
	try { parseRr("hello"); } catch (e) { code = e instanceof RrError ? e.code : "?"; }
	check("other text is still no table", parseRrSystem("hello") === null && code === "not_rr");
	const whole = parseRrSystem("System Name:\tSample\nSystem Type:\tProject 25 Phase I\nSystem ID:\tSysid: 1A2 WACN: BEE00\nRFSS\tSite\tName\tFreqs\n1\t1\tA\t851.0125c\n");
	check("a whole page as before", whole.partial === false && whole.wacn === 0xBEE00 && whole.sysid === 0x1A2 && whole.sites.length === 1);
}

// 2. DMR tone cells
{
	const is = (s, want) => check(`tone "${s}"`, JSON.stringify(parseRrTone(s)) === JSON.stringify(want));
	is("CC 1|TG 100|SL 2", { cc: 1, tg: 100, slot: 2 });
	is("CC 7 TG 31 SL 1", { cc: 7, tg: 31, slot: 1 });
	is("CC 4|TG *|SL *", { cc: 4 });
	is("CC 16", {});
	is("CC 1", { cc: 1 });
	is("SL 3", {});
	is("114.8 PL", { tone: parseRrTone("114.8").tone });
	is("023 DPL", { tone: "D023N" });
	is("293 NAC", { nac: 0x293 });
	is("RAN 5", { ran: 5 });
}
{
	const head = "Frequency\tLicense\tType\tTone\tAlpha Tag\tDescription\tMode\tTag\n";
	const text = `${head}453.1250\tWQQQ999\tRM\tCC 3|TG 100|SL 2\tWorks 1\tPublic works\tDMR\tPublic Works\n` +
		"453.1250\tWQQQ999\tRM\tCC 3\nTG 200\nSL 1\tWorks 2\tRoads\tDMR\tPublic Works\n" +
		"453.2250\tWQQQ999\tRM\tCC 5 TG * SL *\tWorks 3\tParks\tDMR\tPublic Works\n" +
		"453.3250\tWQQQ999\tRM\tCC 3 TG 100 SL 1\tWorks 4\tWater\tDMR\tPublic Works\n";
	const m = empty();
	const r = importRr(m, parseRr(text));
	check("four channels, two talkgroups", r.counts.channels === 4 && r.counts.contacts === 2);
	const c = again(m).channels;
	const row = (x) => [x.name, x.colorCode, x.contact?.id ?? null, x.timeslot].join();
	check("color code, talkgroup and slot", row(c[0]) === "Works 1,3,100,2");
	check("a cell broken over lines", row(c[1]) === "Works 2,3,200,1");
	check("any talkgroup and slot", row(c[2]) === "Works 3,5,,1");
	check("a talkgroup used twice is one contact", c[3].contact === c[0].contact && row(c[3]) === "Works 4,3,100,1");
	check("receive only", c.every((x) => x.rxOnly));
}
console.log(failed ? `${failed} FAILED` : "all passed");
process.exit(failed ? 1 : 0);
