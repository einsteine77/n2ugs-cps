// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 N2UGS
// CHIRP's channel file (WaveX saves one too) and long names in the CSV import. Run: node tools/check_chirp.mjs
import { detect, importTable, importAll, exportTable, exportAll } from "../static/js/codeplug/csv.js";
import { empty, newChannel, validate } from "../static/js/codeplug/model.js";

let failed = 0;
const check = (name, ok, got = "") => {
	console.log((ok ? "ok   " : "FAIL ") + name + (ok ? "" : `: ${JSON.stringify(got)}`));
	if (!ok) failed++;
};
const HEAD = "Location,Name,Frequency,Duplex,Offset,Tone,rToneFreq,cToneFreq,DtcsCode,DtcsPolarity,RxDtcsCode,CrossMode,Mode,TStep,Skip,Power,Comment,URCALL,RPT1CALL,RPT2CALL,DVCODE";
const row = (n, name, f, o = {}) => [n, name, f, o.dup ?? "", o.off ?? "0.600000", o.tone ?? "", o.r ?? "88.5", o.c ?? "88.5", o.d ?? "023", o.pol ?? "NN", o.rd ?? "023", o.x ?? "Tone->Tone", o.mode ?? "FM", "5.00", o.skip ?? "", "5.0W", o.note ?? "", "", "", "", ""].join(",");
const file = (...rows) => [HEAD, ...rows].join("\r\n");
const long = "Long comment from the repeater directory, far over any name";

let text = file(row(0, "Repeater North Hill", "146.940000", { dup: "-", tone: "Tone", r: "107.2", note: long }), row(1, "TSQL", "444.000000", { dup: "+", off: "5.000000", tone: "TSQL", c: "100.0", mode: "NFM" }),
	row(2, "DCS", "146.520000", { tone: "DTCS", d: "023", pol: "NR" }), row(3, "Cross", "147.000000", { dup: "split", off: "147.990000", tone: "Cross", x: "DTCS->Tone", d: "754", pol: "RN", c: "123.0" }),
	row(4, "Listen", "162.550000", { dup: "off", skip: "S" }), row(5, "Air", "118.100000", { mode: "AM" }), row(6, "Digital", "443.000000", { mode: "DMR" }), row(7, "Crossed back", "147.100000", { tone: "Cross", x: "->DTCS", rd: "131" }),
	row(8, "Dstar", "145.670000", { mode: "DV" }), row(9, "Sideband", "50.125000", { mode: "USB" }), row(10, "", "146.550000"));
check("a CHIRP file is channels, not APRS", detect(text) === "channels", detect(text));
const m = empty(), aprs = m.aprs.length;
let r = importTable(m, text), by = Object.fromEntries(m.channels.map((c) => [c.name, c]));
check("every channel but the sideband one", r.added === 10 && m.aprs.length === aprs, r);
check("the sideband one is named as the problem", r.problems.length === 1 && r.problems[0].row === 11 && r.problems[0].column === "Mode" && r.problems[0].skipped, r.problems);
check("names: 16 kept, the rest cut and counted", !!by["Repeater North H"] && r.shortened === 1, Object.keys(by));
const is = (n, o) => check(n, Object.entries(o).every(([k, v]) => by[n]?.[k] === v), by[n]);
is("Repeater North H", { rxHz: 146940000, txHz: 146340000, txTone: "107.2", rxTone: "", bw: 25, mode: "fm" });
is("TSQL", { txHz: 449000000, txTone: "100.0", rxTone: "100.0", bw: 12.5 });
is("DCS", { txHz: 146520000, txTone: "D023N", rxTone: "D023I" });
is("Cross", { txHz: 147990000, txTone: "D754I", rxTone: "123.0" });
is("Crossed back", { txTone: "", rxTone: "D131N" });
is("Listen", { rxOnly: true, allSkip: true, txHz: 162550000 });
is("Air", { kind: 5 });
is("Digital", { mode: "dmr", kind: 0 });
is("Dstar", { kind: 9 });
is("146.550000", { rxHz: 146550000 });
check("no name or frequency is an error in the editor", !validate(m).some((p) => p.level === "error" && ["name", "rxHz", "txHz"].includes(p.field)), validate(m).filter((p) => p.level === "error"));
r = importTable(m, text);
check("the same file again adds nothing", r.added === 0 && r.updated === 10 && r.removed === 0 && m.channels.length === 10, r);
const kept = empty();
kept.channels.push(newChannel({ number: 1, name: "Mine" }));
kept.zones.push({ name: "Home", channels: [kept.channels[0]], slot: null });
r = importTable(kept, text);
check("channels and zones already there stay", r.removed === 0 && kept.channels[0].name === "Mine" && kept.zones[0].channels.length === 1 && new Set(kept.channels.map((c) => c.number)).size === 11, r);

// A cut-down file, as Squawker's airband lists have: no offset or tone columns
const air = empty(), list = "Location,Name,Mode,Frequency,TStep,Power,Comment\n0,Tower,AM,118.6000,25,1.5W,Example tower\n1,Tower,AM,119.0166,25,1.5W,\n2,Radar,AM,233.4000,25,1.5W,\n3,Calling,FM,145.5000,25,1.5W,\n";
check("a cut-down file is channels too", detect(list) === "channels", detect(list));
r = importTable(air, list);
check("its AM channels: receive only, the same name twice stays two", r.added === 4 && !r.problems.length && air.channels.map((c) => c.rxHz).join() === "118600000,119016600,233400000,145500000" && air.channels.every((c) => c.kind === (c.name === "Calling" ? 0 : 5) && (!c.kind || c.rxOnly)), [r, air.channels.map((c) => [c.name, c.kind, c.rxOnly])]);
r = importTable(air, list);
check("and again adds nothing", r.added === 0 && air.channels.length === 4, r);

const big = empty();
r = importTable(big, file(...Array.from({ length: 3088 }, (_, i) => row(i, `Channel number ${i}`, (144 + i * 0.001).toFixed(6)))));
check("more than the radio holds: 1024, and says so", big.channels.length === 1024 && r.added === 1024 && r.problems.length === 1 && r.problems[0].code === "too_many" && r.problems[0].params.count === 3088, [big.channels.length, r.problems.slice(0, 2)]);

// Long names in the editor's own kind of file
const two = empty();
const out = importAll(two, [{ name: "z.csv", text: "Zone Name,Channel Members\nWestern New York State,Repeater North Hill|Repeater North House\n" },
	{ name: "c.csv", text: "Channel Name,RX Frequency[MHz]\nRepeater North Hill,146.94\nRepeater North House,147.00\n" }]);
check("zones: cut to 16, and find channels by their whole names", two.zones[0]?.name === "Western New York" && two.zones[0].channels.map((c) => c.rxHz).join() === "146940000,147000000" && out.results.every((x) => !x.problems.length), out);
check("no transmit column: transmits where it receives", two.channels.every((c) => c.txHz === c.rxHz), two.channels.map((c) => c.txHz));
check("a file with only names isn't taken for APRS", detect("Name,Frequency,Mode\nA,146.5,FM\n") !== "aprs", detect("Name,Frequency,Mode\nA,146.5,FM\n"));
two.aprs.push({ number: 1, name: "HOME", ssid: 7, lat: 0, lon: 0, path1: "WIDE1-1", path2: "", symTable: "/", symCode: ">", comment: "", txHz: 144390000, baud300: false, useFixed: false, qsy: false, silent: false, ambiguity: 0 });
check("the editor's own APRS file is still APRS", detect(exportTable(two, "aprs")) === "aprs");
const back = empty(), again = importAll(back, exportAll(two).map((f) => ({ name: f.name, text: f.data })));
check("the editor's own files go round", back.channels.length === 2 && back.zones[0].channels.length === 2 && back.aprs.length === 1 && again.results.every((x) => !x.problems.length && !x.shortened), again);
console.log(failed ? `${failed} FAILED` : "all ok");
process.exit(failed ? 1 : 0);
